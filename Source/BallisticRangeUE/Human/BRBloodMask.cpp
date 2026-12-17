// W4 BLOOD: bind-pose position maps (see BRBloodMask.h).
#include "Human/BRBloodMask.h"

#include "Async/Async.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/Texture2D.h"
#include "HAL/PlatformTime.h"
#include "ReferenceSkeleton.h"
#include "TextureResource.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"
#if WITH_EDITORONLY_DATA
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#endif

namespace BRBlood
{
namespace
{
inline uint16 Q16(float V) { return static_cast<uint16>(FMath::Clamp(FMath::RoundToInt(V * 65535.f), 0, 65535)); }

float SegBoxDistSq(const FVector3f& A, const FVector3f& B, const FBox3f& Box)
{
	// cheap upper-bound-free estimate: sample the segment (capsules are short relative to the grid)
	float Best = TNumericLimits<float>::Max();
	const int32 N = FMath::Clamp(FMath::CeilToInt((B - A).Size() / 1.5f), 1, 32);
	for (int32 I = 0; I <= N; ++I)
	{
		const FVector3f P = FMath::Lerp(A, B, static_cast<float>(I) / N);
		Best = FMath::Min(Best, Box.ComputeSquaredDistanceToPoint(P));
	}
	return Best;
}
}

FIntVector FPosMap::CellOf(const FVector3f& P) const
{
	const FVector3f L = (P - Bounds.Min) / Cell;
	return FIntVector(FMath::Clamp(FMath::FloorToInt(L.X), 0, Dim.X - 1), FMath::Clamp(FMath::FloorToInt(L.Y), 0, Dim.Y - 1),
	                  FMath::Clamp(FMath::FloorToInt(L.Z), 0, Dim.Z - 1));
}

void FPosMap::Build(int32 InRes, int32 DilateTexels)
{
	const double T0 = FPlatformTime::Seconds();
	Res = FMath::Clamp(InRes, 64, 4096);
	const int32 NT = Tris.Num() / 3;
	Bounds = FBox3f(ForceInit);
	for (const FVector3f& V : Verts)
	{
		Bounds += V;
	}
	Bounds = Bounds.ExpandBy(1.f);
	BoundsMin = Bounds.Min;
	BoundsSize = Bounds.GetSize().ComponentMax(FVector3f(1.f));
	// ─── rasterise UV0 -> reference position (texel centres, barycentric) ──────────────────────────────────────────
	TArray<float> Pos;
	Pos.SetNumZeroed(Res * Res * 3);
	TArray<int32> Owner;
	Owner.Init(-1, Res * Res);
	TriUVBox.SetNum(NT);
	TriBox.SetNum(NT);
	AreaCm2 = 0.f;
	for (int32 T = 0; T < NT; ++T)
	{
		const int32 I0 = Tris[T * 3], I1 = Tris[T * 3 + 1], I2 = Tris[T * 3 + 2];
		const FVector2f U0 = UVs[I0] * Res, U1 = UVs[I1] * Res, U2 = UVs[I2] * Res;
		const FVector3f P0 = Verts[I0], P1 = Verts[I1], P2 = Verts[I2];
		AreaCm2 += 0.5f * FVector3f::CrossProduct(P1 - P0, P2 - P0).Size();
		FBox2f Ub(ForceInit);
		Ub += U0;
		Ub += U1;
		Ub += U2;
		TriUVBox[T] = Ub;
		FBox3f Pb(ForceInit);
		Pb += P0;
		Pb += P1;
		Pb += P2;
		TriBox[T] = Pb;
		const float Den = (U1.Y - U2.Y) * (U0.X - U2.X) + (U2.X - U1.X) * (U0.Y - U2.Y);
		if (FMath::Abs(Den) < 1e-9f)
		{
			continue;
		}
		const int32 X0 = FMath::Clamp(FMath::FloorToInt(Ub.Min.X - 0.5f), 0, Res - 1), X1 = FMath::Clamp(FMath::CeilToInt(Ub.Max.X + 0.5f), 0, Res - 1);
		const int32 Y0 = FMath::Clamp(FMath::FloorToInt(Ub.Min.Y - 0.5f), 0, Res - 1), Y1 = FMath::Clamp(FMath::CeilToInt(Ub.Max.Y + 0.5f), 0, Res - 1);
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			for (int32 X = X0; X <= X1; ++X)
			{
				const FVector2f C(X + 0.5f, Y + 0.5f);
				const float W0 = ((U1.Y - U2.Y) * (C.X - U2.X) + (U2.X - U1.X) * (C.Y - U2.Y)) / Den;
				const float W1 = ((U2.Y - U0.Y) * (C.X - U2.X) + (U0.X - U2.X) * (C.Y - U2.Y)) / Den;
				const float W2 = 1.f - W0 - W1;
				if (W0 < -1e-4f || W1 < -1e-4f || W2 < -1e-4f)
				{
					continue;
				}
				const FVector3f P = P0 * W0 + P1 * W1 + P2 * W2;
				const int32 Ti = Y * Res + X;
				if (Owner[Ti] >= 0)
				{
					// already written by another triangle: an overlap when the two surface points are far apart in 3D
					const FVector3f Q(Pos[Ti * 3], Pos[Ti * 3 + 1], Pos[Ti * 3 + 2]);
					if (FVector3f::DistSquared(P, Q) > 4.f)
					{
						++OverlapTexels;
						if (TriInput.IsValidIndex(T) && TriInput.IsValidIndex(Owner[Ti]))
						{
							OverlapByInput.SetNumZeroed(InputNames.Num());
							if (OverlapByInput.IsValidIndex(TriInput[T]))
							{
								++OverlapByInput[TriInput[T]];
							}
							if (OverlapByInput.IsValidIndex(TriInput[Owner[Ti]]) && TriInput[Owner[Ti]] != TriInput[T])
							{
								++OverlapByInput[TriInput[Owner[Ti]]];
							}
						}
					}
					continue;
				}
				Owner[Ti] = T;
				Pos[Ti * 3] = P.X;
				Pos[Ti * 3 + 1] = P.Y;
				Pos[Ti * 3 + 2] = P.Z;
			}
		}
	}
	// ─── dilate into the gutters (each pass: an empty texel takes the mean of its covered 8-neighbours) ────────────
	TArray<uint8> State;   // 0 empty, 1 covered, 2 gutter
	State.SetNumZeroed(Res * Res);
	Covered = 0;
	for (int32 I = 0; I < Res * Res; ++I)
	{
		if (Owner[I] >= 0)
		{
			State[I] = 1;
			++Covered;
		}
	}
	Gutter = 0;
	TArray<int32> Fill;
	TArray<FVector3f> FillPos;
	for (int32 Pass = 0; Pass < DilateTexels; ++Pass)
	{
		Fill.Reset();
		FillPos.Reset();
		for (int32 Y = 0; Y < Res; ++Y)
		{
			for (int32 X = 0; X < Res; ++X)
			{
				const int32 I = Y * Res + X;
				if (State[I] != 0)
				{
					continue;
				}
				FVector3f S = FVector3f::ZeroVector;
				int32 N = 0;
				for (int32 Dy = -1; Dy <= 1; ++Dy)
				{
					for (int32 Dx = -1; Dx <= 1; ++Dx)
					{
						const int32 Xx = X + Dx, Yy = Y + Dy;
						if ((Dx || Dy) && Xx >= 0 && Yy >= 0 && Xx < Res && Yy < Res && State[Yy * Res + Xx] != 0)
						{
							const int32 J = Yy * Res + Xx;
							S += FVector3f(Pos[J * 3], Pos[J * 3 + 1], Pos[J * 3 + 2]);
							++N;
						}
					}
				}
				if (N > 0)
				{
					Fill.Add(I);
					FillPos.Add(S / N);
				}
			}
		}
		for (int32 K = 0; K < Fill.Num(); ++K)
		{
			const int32 I = Fill[K];
			State[I] = 2;
			Pos[I * 3] = FillPos[K].X;
			Pos[I * 3 + 1] = FillPos[K].Y;
			Pos[I * 3 + 2] = FillPos[K].Z;
		}
		Gutter += Fill.Num();
		if (Fill.Num() == 0)
		{
			break;
		}
	}
	Texels.SetNumZeroed(Res * Res * 4);
	for (int32 I = 0; I < Res * Res; ++I)
	{
		if (State[I] == 0)
		{
			continue;
		}
		const FVector3f P(Pos[I * 3], Pos[I * 3 + 1], Pos[I * 3 + 2]);
		const FVector3f N = (P - BoundsMin) / BoundsSize;
		Texels[I * 4 + 0] = Q16(N.X);
		Texels[I * 4 + 1] = Q16(N.Y);
		Texels[I * 4 + 2] = Q16(N.Z);
		Texels[I * 4 + 3] = State[I] == 1 ? 65535 : 32768;
	}
	// ─── grid (CSR) of triangles and vertices ───────────────────────────────────────────────────────────────────────
	const FVector3f Sz = Bounds.GetSize();
	Dim = FIntVector(FMath::Max(1, FMath::CeilToInt(Sz.X / Cell)), FMath::Max(1, FMath::CeilToInt(Sz.Y / Cell)), FMath::Max(1, FMath::CeilToInt(Sz.Z / Cell)));
	const int32 NC = Dim.X * Dim.Y * Dim.Z;
	TArray<TArray<int32>> CT, CV;
	CT.SetNum(NC);
	CV.SetNum(NC);
	for (int32 T = 0; T < NT; ++T)
	{
		const FIntVector A = CellOf(TriBox[T].Min), B = CellOf(TriBox[T].Max);
		for (int32 Z = A.Z; Z <= B.Z; ++Z)
			for (int32 Y = A.Y; Y <= B.Y; ++Y)
				for (int32 X = A.X; X <= B.X; ++X)
				{
					CT[CellIndex(FIntVector(X, Y, Z))].Add(T);
				}
	}
	for (int32 V = 0; V < Verts.Num(); ++V)
	{
		CV[CellIndex(CellOf(Verts[V]))].Add(V);
	}
	TriStart.SetNum(NC + 1);
	VertStart.SetNum(NC + 1);
	TriList.Reset();
	VertList.Reset();
	for (int32 C = 0; C < NC; ++C)
	{
		TriStart[C] = TriList.Num();
		TriList.Append(CT[C]);
		VertStart[C] = VertList.Num();
		VertList.Append(CV[C]);
	}
	TriStart[NC] = TriList.Num();
	VertStart[NC] = VertList.Num();
	// coarse mirror samples: the covered texel at each coarse cell centre, with the nearest vertex's normal / bone
	CoarsePos.SetNumZeroed(CoarseRes * CoarseRes);
	CoarseNrm.SetNumZeroed(CoarseRes * CoarseRes);
	CoarseBone.Init(-1, CoarseRes * CoarseRes);
	bGridReady = true;   // NearestVertex below needs the grid; bReady is published only at the very end
	for (int32 Cy = 0; Cy < CoarseRes; ++Cy)
	{
		for (int32 Cx = 0; Cx < CoarseRes; ++Cx)
		{
			const int32 X = FMath::Min(Res - 1, static_cast<int32>((Cx + 0.5f) * Res / CoarseRes)), Y = FMath::Min(Res - 1, static_cast<int32>((Cy + 0.5f) * Res / CoarseRes));
			const int32 I = Y * Res + X;
			if (State[I] != 1)
			{
				continue;
			}
			const FVector3f P(Pos[I * 3], Pos[I * 3 + 1], Pos[I * 3 + 2]);
			const int32 V = NearestVertex(P, 4.f);
			if (V == INDEX_NONE)
			{
				continue;
			}
			const int32 Ci = Cy * CoarseRes + Cx;
			CoarsePos[Ci] = P;
			CoarseNrm[Ci] = Normals[V].GetSafeNormal();
			CoarseBone[Ci] = VertBone[V];
		}
	}
	BakeMs = static_cast<float>((FPlatformTime::Seconds() - T0) * 1000.0);
	bReady.store(true);   // last: the game thread reads Texels / grid / coarse arrays only after this
}

bool FPosMap::TexelPos(int32 X, int32 Y, FVector3f& Out, bool* bGutter) const
{
	if (X < 0 || Y < 0 || X >= Res || Y >= Res || Texels.Num() < Res * Res * 4)
	{
		return false;
	}
	const int32 I = (Y * Res + X) * 4;
	if (Texels[I + 3] == 0)
	{
		return false;
	}
	Out = BoundsMin + FVector3f(Texels[I] / 65535.f, Texels[I + 1] / 65535.f, Texels[I + 2] / 65535.f) * BoundsSize;
	if (bGutter)
	{
		*bGutter = Texels[I + 3] != 65535;
	}
	return true;
}

// W11 BLOOD (perf): merge the per-triangle UV boxes of a splat into islands. The W4 loop restarted its pair scan after every
// single merge: O(N^2) box tests for N triangles in reach (a .50 exit / a soak on the 48k-triangle MetaHuman face posmap:
// N in the thousands -> the 140 ms BRBloodComponent tick STUTTER traced, 16-108 ms first flushes in b0). Union-find over
// boxes that share a coarse UV grid cell (each box only tests the boxes already in its cells), then the greedy loop on the
// few component boxes so the result is the same set of stable, non-overlapping islands.
void FPosMap::BeginTriVisit() const
{
	const int32 NT = Tris.Num() / 3;
	if (TriStamp.Num() != NT)
	{
		TriStamp.Init(0u, NT);
		TriStampGen = 0;
	}
	if (++TriStampGen == 0)
	{
		FMemory::Memzero(TriStamp.GetData(), TriStamp.Num() * sizeof(uint32));
		TriStampGen = 1;
	}
}

static void BRBMaskMergeBoxes(TArray<FBox2f>& Boxes)
{
	// W11 BLOOD (perf, v2): islands by a coarse occupancy grid over the boxes' UV extent (each box marks the grid cells it covers,
	// 8-connected cells form a component, every box joins the component of its cells): O(N + cells). The pairwise union-find
	// (v1) still tested each box against hundreds of neighbours on the dense MetaHuman face / .50 exits (13-480 ms flushes, p1n).
	// Boxes in neighbouring cells merge even when they do not touch: a little more canvas area, same painted result.
	const int32 N = Boxes.Num();
	if (N > 16)
	{
		FBox2f All(ForceInit);
		for (const FBox2f& B : Boxes)
		{
			All += B;
		}
		const FVector2f Ext = All.GetSize();
		const float Cell = FMath::Max(8.f, FMath::Max(Ext.X, Ext.Y) / 64.f);
		const int32 Gx = FMath::Clamp(FMath::FloorToInt(Ext.X / Cell) + 1, 1, 66), Gy = FMath::Clamp(FMath::FloorToInt(Ext.Y / Cell) + 1, 1, 66);
		TArray<int32> Comp;
		Comp.Init(-2, Gx * Gy);   // -2 empty, -1 marked, >= 0 component
		auto Range = [&](const FBox2f& B, int32& X0, int32& X1, int32& Y0, int32& Y1) {
			X0 = FMath::Clamp(FMath::FloorToInt((B.Min.X - All.Min.X) / Cell), 0, Gx - 1);
			X1 = FMath::Clamp(FMath::FloorToInt((B.Max.X - All.Min.X) / Cell), 0, Gx - 1);
			Y0 = FMath::Clamp(FMath::FloorToInt((B.Min.Y - All.Min.Y) / Cell), 0, Gy - 1);
			Y1 = FMath::Clamp(FMath::FloorToInt((B.Max.Y - All.Min.Y) / Cell), 0, Gy - 1);
		};
		for (const FBox2f& B : Boxes)
		{
			int32 X0, X1, Y0, Y1;
			Range(B, X0, X1, Y0, Y1);
			for (int32 Y = Y0; Y <= Y1; ++Y)
			{
				for (int32 X = X0; X <= X1; ++X)
				{
					Comp[Y * Gx + X] = -1;
				}
			}
		}
		int32 NComp = 0;
		TArray<int32> Stack;
		for (int32 C0 = 0; C0 < Comp.Num(); ++C0)
		{
			if (Comp[C0] != -1)
			{
				continue;
			}
			Comp[C0] = NComp;
			Stack.Reset();
			Stack.Add(C0);
			while (Stack.Num() > 0)
			{
				const int32 C = Stack.Pop(EAllowShrinking::No);
				const int32 Cx = C % Gx, Cy = C / Gx;
				for (int32 Dy = -1; Dy <= 1; ++Dy)
				{
					for (int32 Dx = -1; Dx <= 1; ++Dx)
					{
						const int32 X = Cx + Dx, Y = Cy + Dy;
						if (X >= 0 && Y >= 0 && X < Gx && Y < Gy && Comp[Y * Gx + X] == -1)
						{
							Comp[Y * Gx + X] = NComp;
							Stack.Add(Y * Gx + X);
						}
					}
				}
			}
			++NComp;
		}
		TArray<FBox2f> Out;
		Out.Init(FBox2f(ForceInit), NComp);
		for (const FBox2f& B : Boxes)
		{
			int32 X0, X1, Y0, Y1;
			Range(B, X0, X1, Y0, Y1);
			const int32 Ci = Comp[Y0 * Gx + X0];
			if (Out.IsValidIndex(Ci))
			{
				Out[Ci] += B;
			}
		}
		Boxes = MoveTemp(Out);
	}
	// the component boxes may still overlap each other (a union box can reach a neighbour island): greedy until stable
	bool bMerged = true;
	while (bMerged && Boxes.Num() > 1)
	{
		bMerged = false;
		for (int32 I = 0; I < Boxes.Num() && !bMerged; ++I)
		{
			for (int32 J = I + 1; J < Boxes.Num(); ++J)
			{
				if (Boxes[I].Intersect(Boxes[J]))
				{
					Boxes[I] += Boxes[J];
					Boxes.RemoveAtSwap(J);
					bMerged = true;
					break;
				}
			}
		}
	}
}

int32 FPosMap::QueryRects(const FVector3f& A, const FVector3f& B, float R, int32 Pad, TArray<FIntRect>& Out, int32 MaxRects) const
{
	Out.Reset();
	if (!bReady.load() || TriStart.Num() == 0)
	{
		return 0;
	}
	FBox3f Q(ForceInit);
	Q += A;
	Q += B;
	Q = Q.ExpandBy(R);
	if (!Q.Intersect(Bounds))
	{
		return 0;
	}
	const FIntVector C0 = CellOf(Q.Min), C1 = CellOf(Q.Max);
	BeginTriVisit();   // W11 BLOOD: visit stamps instead of a TSet per query
	TArray<FBox2f> Boxes;
	const float R2 = R * R;
	for (int32 Z = C0.Z; Z <= C1.Z; ++Z)
		for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
			for (int32 X = C0.X; X <= C1.X; ++X)
			{
				const int32 C = CellIndex(FIntVector(X, Y, Z));
				for (int32 K = TriStart[C]; K < TriStart[C + 1]; ++K)
				{
					const int32 T = TriList[K];
					if (!FirstTriVisit(T) || SegBoxDistSq(A, B, TriBox[T]) > R2)
					{
						continue;
					}
					Boxes.Add(TriUVBox[T].ExpandBy(static_cast<float>(Pad)));
				}
			}
	// merge overlapping boxes (islands) until stable
	BRBMaskMergeBoxes(Boxes);   // W11 BLOOD: grid union-find first (the greedy restart loop below was O(N^2) in triangles)
	while (Boxes.Num() > MaxRects)
	{
		// too many islands: merge the two smallest
		Boxes.Sort([](const FBox2f& L, const FBox2f& Rr) { return L.GetArea() < Rr.GetArea(); });
		Boxes[0] += Boxes[1];
		Boxes.RemoveAt(1);
	}
	for (const FBox2f& Bx : Boxes)
	{
		FIntRect Rc(FMath::Clamp(FMath::FloorToInt(Bx.Min.X), 0, Res), FMath::Clamp(FMath::FloorToInt(Bx.Min.Y), 0, Res),
		            FMath::Clamp(FMath::CeilToInt(Bx.Max.X), 0, Res), FMath::Clamp(FMath::CeilToInt(Bx.Max.Y), 0, Res));
		if (Rc.Width() > 0 && Rc.Height() > 0)
		{
			Out.Add(Rc);
		}
	}
	return Out.Num();
}

int32 FPosMap::NearestVertex(const FVector3f& P, float MaxDist, float* OutDist, const TArray<bool>* SkipBone) const
{
	if ((!bReady.load() && !bGridReady) || VertStart.Num() == 0)
	{
		return INDEX_NONE;
	}
	const FIntVector C0 = CellOf(P - FVector3f(MaxDist)), C1 = CellOf(P + FVector3f(MaxDist));
	int32 Best = INDEX_NONE;
	float BestD = MaxDist * MaxDist;
	for (int32 Z = C0.Z; Z <= C1.Z; ++Z)
		for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
			for (int32 X = C0.X; X <= C1.X; ++X)
			{
				const int32 C = CellIndex(FIntVector(X, Y, Z));
				for (int32 K = VertStart[C]; K < VertStart[C + 1]; ++K)
				{
					if (SkipBone)
					{
						const int32 Vb = VertBone.IsValidIndex(VertList[K]) ? VertBone[VertList[K]] : -1;
						if (SkipBone->IsValidIndex(Vb) && (*SkipBone)[Vb])
						{
							continue;
						}
					}
					const float D = FVector3f::DistSquared(Verts[VertList[K]], P);
					if (D < BestD)
					{
						BestD = D;
						Best = VertList[K];
					}
				}
			}
	if (OutDist)
	{
		*OutDist = Best != INDEX_NONE ? FMath::Sqrt(BestD) : MaxDist;
	}
	return Best;
}

// ─── W9 MHGORE (ADD): skip the inputs a MetaHuman face replaces (the hidden MakeHuman head) ─────────────────────────
int32 FPosMap::QueryRectsSkip(const FVector3f& A, const FVector3f& B, float R, int32 Pad, TArray<FIntRect>& Out, const TArray<bool>& SkipInput, int32 MaxRects) const
{
	Out.Reset();
	if (!bReady.load() || TriStart.Num() == 0)
	{
		return 0;
	}
	FBox3f Q(ForceInit);
	Q += A;
	Q += B;
	Q = Q.ExpandBy(R);
	if (!Q.Intersect(Bounds))
	{
		return 0;
	}
	const FIntVector C0 = CellOf(Q.Min), C1 = CellOf(Q.Max);
	BeginTriVisit();   // W11 BLOOD: visit stamps instead of a TSet per query
	TArray<FBox2f> Boxes;
	const float R2 = R * R;
	for (int32 Z = C0.Z; Z <= C1.Z; ++Z)
		for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
			for (int32 X = C0.X; X <= C1.X; ++X)
			{
				const int32 C = CellIndex(FIntVector(X, Y, Z));
				for (int32 K = TriStart[C]; K < TriStart[C + 1]; ++K)
				{
					const int32 T = TriList[K];
					const int32 Ti = TriInput.IsValidIndex(T) ? TriInput[T] : -1;
					if (SkipInput.IsValidIndex(Ti) && SkipInput[Ti])
					{
						continue;
					}
					if (!FirstTriVisit(T) || SegBoxDistSq(A, B, TriBox[T]) > R2)
					{
						continue;
					}
					Boxes.Add(TriUVBox[T].ExpandBy(static_cast<float>(Pad)));
				}
			}
	BRBMaskMergeBoxes(Boxes);   // W11 BLOOD: grid union-find first (the greedy restart loop below was O(N^2) in triangles)
	while (Boxes.Num() > MaxRects)
	{
		Boxes.Sort([](const FBox2f& L, const FBox2f& Rr) { return L.GetArea() < Rr.GetArea(); });
		Boxes[0] += Boxes[1];
		Boxes.RemoveAt(1);
	}
	for (const FBox2f& Bx : Boxes)
	{
		const FIntPoint Mn(FMath::Clamp(FMath::FloorToInt(Bx.Min.X), 0, Res), FMath::Clamp(FMath::FloorToInt(Bx.Min.Y), 0, Res));
		const FIntPoint Mx(FMath::Clamp(FMath::CeilToInt(Bx.Max.X), 0, Res), FMath::Clamp(FMath::CeilToInt(Bx.Max.Y), 0, Res));
		if (Mx.X > Mn.X && Mx.Y > Mn.Y)
		{
			Out.Add(FIntRect(Mn, Mx));
		}
	}
	return Out.Num();
}

int32 FPosMap::NearestVertexSkip(const FVector3f& P, float MaxDist, const TArray<bool>& SkipInput, float* OutDist, const TArray<bool>* SkipBone) const
{
	if ((!bReady.load() && !bGridReady) || VertStart.Num() == 0)
	{
		return INDEX_NONE;
	}
	const FIntVector C0 = CellOf(P - FVector3f(MaxDist)), C1 = CellOf(P + FVector3f(MaxDist));
	int32 Best = INDEX_NONE;
	float BestD = MaxDist * MaxDist;
	for (int32 Z = C0.Z; Z <= C1.Z; ++Z)
		for (int32 Y = C0.Y; Y <= C1.Y; ++Y)
			for (int32 X = C0.X; X <= C1.X; ++X)
			{
				const int32 C = CellIndex(FIntVector(X, Y, Z));
				for (int32 K = VertStart[C]; K < VertStart[C + 1]; ++K)
				{
					const int32 Vi = VertList[K];
					const int32 In = VertInput.IsValidIndex(Vi) ? VertInput[Vi] : -1;
					if (SkipInput.IsValidIndex(In) && SkipInput[In])
					{
						continue;
					}
					if (SkipBone)
					{
						const int32 Vb = VertBone.IsValidIndex(Vi) ? VertBone[Vi] : -1;
						if (SkipBone->IsValidIndex(Vb) && (*SkipBone)[Vb])
						{
							continue;
						}
					}
					const float D = FVector3f::DistSquared(Verts[Vi], P);
					if (D < BestD)
					{
						BestD = D;
						Best = Vi;
					}
				}
			}
	if (OutDist)
	{
		*OutDist = Best != INDEX_NONE ? FMath::Sqrt(BestD) : MaxDist;
	}
	return Best;
}

TSharedPtr<FPosMap, ESPMode::ThreadSafe> StartPosMapBake(const TArray<FBakeInput>& Inputs, FName Name, int32 Res, int32 DilateTexels)
{
#if WITH_EDITORONLY_DATA
	TSharedPtr<FPosMap, ESPMode::ThreadSafe> M = MakeShared<FPosMap, ESPMode::ThreadSafe>();
	M->MeshName = Name;
	TMap<FName, int32> BoneIdx;
	for (const FBakeInput& In : Inputs)
	{
		const USkeletalMesh* Sk = Cast<USkeletalMesh>(In.Mesh);
		const FSkeletalMeshModel* Model = Sk ? Sk->GetImportedModel() : nullptr;
		if (!Model || Model->LODModels.Num() == 0)
		{
			continue;
		}
		const int32 Li = FMath::Clamp(In.Lod, 0, Model->LODModels.Num() - 1);   // W9 MHGORE: 0 for every old input
		const FSkeletalMeshLODModel& L = Model->LODModels[Li];
		const FReferenceSkeleton& Ref = Sk->GetRefSkeleton();
		const int32 InputIdx = M->InputNames.Add(Sk->GetName());
		// LOD0 material remap (LODInfo.LODMaterialMap), else the section's own material index
		const FSkeletalMeshLODInfo* Info = Sk->GetLODInfo(Li);
		for (int32 Si = 0; Si < L.Sections.Num(); ++Si)
		{
			const FSkelMeshSection& S = L.Sections[Si];
			int32 Mat = S.MaterialIndex;
			if (Info && Info->LODMaterialMap.IsValidIndex(Si) && Info->LODMaterialMap[Si] != INDEX_NONE)
			{
				Mat = Info->LODMaterialMap[Si];
			}
			if (S.bDisabled || (In.Slots.Num() > 0 && !In.Slots.Contains(Mat)))
			{
				continue;
			}
			const int32 Base = M->Verts.Num();
			FBox2f Ub(ForceInit);
			for (const FSoftSkinVertex& Sv : S.SoftVertices)
			{
				Ub += Sv.UVs[0];
			}
			uint32 MinIx = MAX_uint32, MaxIx = 0;
			for (uint32 T = 0; T < S.NumTriangles * 3; ++T)
			{
				const uint32 Ix = S.BaseIndex + T;
				if (L.IndexBuffer.IsValidIndex(Ix))
				{
					MinIx = FMath::Min(MinIx, L.IndexBuffer[Ix]);
					MaxIx = FMath::Max(MaxIx, L.IndexBuffer[Ix]);
				}
			}
			if (M->InputNames.Num() == 0 || M->InputNames.Last() != Sk->GetName())
			{
				// (one name per mesh; TriInput below indexes the mesh being added)
			}
			M->InputInfo += FString::Printf(TEXT("[%s sec %d mat %d: %d verts (base %u), %u tris, idx %u..%u, uv0 (%.3f,%.3f)-(%.3f,%.3f)] "), *Sk->GetName(), Si, Mat,
			                                S.SoftVertices.Num(), S.BaseVertexIndex, S.NumTriangles, MinIx, MaxIx, Ub.Min.X, Ub.Min.Y, Ub.Max.X, Ub.Max.Y);
			for (int32 I = 0; I < S.SoftVertices.Num(); ++I)
			{
				const FSoftSkinVertex& V = S.SoftVertices[I];
				if (In.bRefXform)
				{
					// W9 MHGORE: MetaHuman face -> the body's reference component space
					M->Verts.Add(FVector3f(In.RefXform.TransformPosition(FVector(V.Position))));
					M->Normals.Add(FVector3f(In.RefXform.TransformVectorNoScale(FVector(V.TangentZ.X, V.TangentZ.Y, V.TangentZ.Z))));
				}
				else
				{
				M->Verts.Add(V.Position);
				M->Normals.Add(FVector3f(V.TangentZ.X, V.TangentZ.Y, V.TangentZ.Z));
				}
				M->VertInput.Add(InputIdx);   // W9 MHGORE
				M->UVs.Add(V.UVs[0]);
				int32 BestW = -1, BestB = 0;
				for (int32 K = 0; K < MAX_TOTAL_INFLUENCES; ++K)
				{
					if (V.InfluenceWeights[K] > BestW && S.BoneMap.IsValidIndex(V.InfluenceBones[K]))
					{
						BestW = V.InfluenceWeights[K];
						BestB = S.BoneMap[V.InfluenceBones[K]];
					}
				}
				FName Bn = Ref.IsValidIndex(BestB) ? Ref.GetBoneName(BestB) : NAME_None;
				if (In.bRefXform && In.BodyBones.Num() > 0)
				{
					// W9 MHGORE: nearest ancestor the body skeleton has (FACIAL_* -> head)
					int32 Ai = BestB;
					while (Ref.IsValidIndex(Ai) && !In.BodyBones.Contains(Ref.GetBoneName(Ai)))
					{
						Ai = Ref.GetParentIndex(Ai);
					}
					Bn = Ref.IsValidIndex(Ai) ? Ref.GetBoneName(Ai) : NAME_None;
				}
				int32* Found = BoneIdx.Find(Bn);
				if (!Found)
				{
					Found = &BoneIdx.Add(Bn, M->BoneNames.Add(Bn));
				}
				M->VertBone.Add(*Found);
			}
			for (uint32 T = 0; T < S.NumTriangles; ++T)
			{
				for (int32 K = 0; K < 3; ++K)
				{
					const uint32 Ix = S.BaseIndex + T * 3 + K;
					const int32 G = L.IndexBuffer.IsValidIndex(Ix) ? static_cast<int32>(L.IndexBuffer[Ix]) - static_cast<int32>(S.BaseVertexIndex) : 0;
					M->Tris.Add(Base + FMath::Clamp(G, 0, FMath::Max(0, S.SoftVertices.Num() - 1)));
				}
				M->TriInput.Add(InputIdx);
			}
		}
	}
	if (M->Tris.Num() < 3 || M->Verts.Num() < 3)
	{
		return nullptr;
	}
	TWeakPtr<FPosMap, ESPMode::ThreadSafe> W = M;
	Async(EAsyncExecution::ThreadPool, [W, Res, DilateTexels]() {
		if (TSharedPtr<FPosMap, ESPMode::ThreadSafe> P = W.Pin())
		{
			P->Build(Res, DilateTexels);
		}
	});
	return M;
#else
	return nullptr;
#endif
}

UTexture2D* CreatePosMapTexture(const FPosMap& Map, UObject* Outer)
{
	if (!Map.bReady.load() || Map.Texels.Num() != Map.Res * Map.Res * 4)
	{
		return nullptr;
	}
	// W11 BLOOD: a unique name. CreateTransient with an existing name (a second bake whose truncated key matches, e.g. the
	// MetaHuman faces after "revive all humans") replaces the old texture in place and stalls the game thread on its render
	// resource ("Gamethread hitch waiting for resource cleanup ... overwrite took 1-9 ms", 6 per revive in the user's play.log).
	const FName TexName = MakeUniqueObjectName(GetTransientPackage(), UTexture2D::StaticClass(), FName(*FString::Printf(TEXT("BRB_PosMap_%s"), *Map.MeshName.ToString().Left(80))));
	UTexture2D* T = UTexture2D::CreateTransient(Map.Res, Map.Res, PF_R16G16B16A16_UNORM, TexName);
	if (!T)
	{
		return nullptr;
	}
	T->SRGB = false;
	T->Filter = TF_Nearest;
	T->AddressX = TA_Clamp;
	T->AddressY = TA_Clamp;
	T->NeverStream = true;
	T->LODGroup = TEXTUREGROUP_Pixels2D;
	if (FTexturePlatformData* PD = T->GetPlatformData())
	{
		if (PD->Mips.Num() > 0)
		{
			void* Dst = PD->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
			FMemory::Memcpy(Dst, Map.Texels.GetData(), Map.Texels.Num() * sizeof(uint16));
			PD->Mips[0].BulkData.Unlock();
		}
	}
	T->UpdateResource();
	return T;
}
}
