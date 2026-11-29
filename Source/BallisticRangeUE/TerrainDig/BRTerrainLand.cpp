// TERRAIN (wave 3): landscape access for the dig system -- exact collision heights (Chaos heightfield triangles), the
// collision HOLE SWAP (S1) and the render hole mask.
//
// Hole swap (game code, -game): landscape collision edits at runtime are editor-only (UpdateHeightfieldRegion needs the
// editor heightfield and would dereference a union that only exists in editor worlds), so we follow Epic's pattern
// (LandscapeCollision.cpp UpdateHeightfieldRegion): inside FPhysicsCommand::ExecuteWrite build a NEW Chaos::FHeightField
// (same samples, hole cells = material index 255, HeightField.cpp IsHole) in place of the identity-transformed original
// (OnCreatePhysicsState wraps it in TImplicitObjectTransformed(identity); a new instantiation of that template would not
// link - Chaos does not export the TAABB methods it needs - so the bare scaled heightfield is used), SetGeometry (shapes
// are re-used index by index, so filters / materials stay,
// ShapeInstance.cpp UpdateShapesArrayFromGeometryImpl) and UpdateActorInAccelerationStructure. The original geometry is
// kept and set back on reset. Never edits a heightfield in place (it is shared with the cooked data).
#include "TerrainDig/BRTerrainDigInternal.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Landscape.h"
#include "LandscapeProxy.h"
#include "LandscapeHeightfieldCollisionComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "TextureResource.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "Physics/PhysicsInterfaceCore.h"
#include "Physics/Experimental/PhysScene_Chaos.h"
#include "PhysicsProxy/SingleParticlePhysicsProxy.h"
#include "Chaos/ParticleHandle.h"
#include "Chaos/HeightField.h"
#include "Chaos/ImplicitObjectTransformed.h"
#include "Chaos/ImplicitObjectUnion.h"

namespace BRTerrain
{
struct FHf
{
	TWeakObjectPtr<ULandscapeHeightfieldCollisionComponent> Comp;
	FIntPoint BaseQuad = FIntPoint(0, 0);   // landscape render quad of cell (0,0)
	int32 CellQuads = 1;                    // render quads per collision cell
	int32 Rows = 0, Cols = 0;               // vertices
	FVector Pos = FVector::ZeroVector;      // component world location
	Chaos::FVec3 HfScale = Chaos::FVec3(1); // scale set on the Chaos heightfield (cm per col / row / height unit)
	Chaos::FHeightFieldPtr Src;             // original complex heightfield (held)
	TArray<uint16> Raw;                     // recovered samples (lazy, first swap)
	TArray<uint8> Mats;                     // original cell material indices (lazy)
	Chaos::FImplicitObjectPtr OrigGeom;     // body geometry before our first swap
	bool bSwapped = false;
	int32 HoleCount = 0;
	int32 Swaps = 0;
	double LastMs = 0.0, MaxMs = 0.0;

	bool Valid() const { return Comp.IsValid() && Src.IsValid() && Rows > 1 && Cols > 1; }
	bool Bind()
	{
		ULandscapeHeightfieldCollisionComponent* C = Comp.Get();
		if (!C)
		{
			return false;
		}
		if (!Src.IsValid())
		{
			if (!C->HeightfieldRef.IsValid() || !C->HeightfieldRef->HeightfieldGeometry.IsValid())
			{
				return false;
			}
			Src = C->HeightfieldRef->HeightfieldGeometry;
			Rows = Src->GetNumRows();
			Cols = Src->GetNumCols();
			// same scale OnCreatePhysicsState gives the geometry (LandscapeCollision.cpp:388-411)
			const FVector Ls = C->GetComponentTransform().GetScale3D();
			const FVector Sg = Ls.GetSignVector();
			const double Cs = C->CollisionScale;
			HfScale = Chaos::FVec3(FMath::Abs(Ls.X) * Cs * Sg.X, FMath::Abs(Ls.Y) * Cs * Sg.Y, FMath::Abs(Ls.Z) / 128.0 * Sg.Z);   // LANDSCAPE_ZSCALE = 1/128
		}
		return Rows > 1 && Cols > 1;
	}
	double H(int32 Col, int32 Row) const { return Src->GetHeight(Row * Cols + Col); }
	void Capture()
	{
		if (Raw.Num() == Rows * Cols)
		{
			return;
		}
		Raw.SetNumUninitialized(Rows * Cols);
		for (int32 I = 0; I < Raw.Num(); ++I)
		{
			// stored as (sample - 32768) quantised over the component's range: rounding recovers the integer sample
			Raw[I] = static_cast<uint16>(FMath::Clamp(FMath::RoundToInt(Src->GetHeight(I) + 32768.0), 0, 65535));
		}
		const int32 NCells = (Rows - 1) * (Cols - 1);
		Mats.SetNumUninitialized(NCells);
		const Chaos::FImplicitObject* Base = Src.GetReference();
		for (int32 I = 0; I < NCells; ++I)
		{
			Mats[I] = static_cast<uint8>(Base->GetMaterialIndex(static_cast<uint32>(I * 2)));   // virtual: handles the 1-material case
		}
	}
	/** Swaps the body geometry to a copy of the original with Cells as holes (empty = the original). */
	bool Swap(UWorld* World, const TSet<int32>& Cells)
	{
		ULandscapeHeightfieldCollisionComponent* C = Comp.Get();
		if (!C || !Bind() || !World || !World->GetPhysicsScene())
		{
			return false;
		}
		FPhysicsActorHandle Actor = C->BodyInstance.GetPhysicsActor();
		if (!Actor)
		{
			return false;
		}
		const double T0 = FPlatformTime::Seconds();
		Chaos::FHeightFieldPtr NewHf;
		if (Cells.Num() > 0)
		{
			Capture();
			TArray<uint8> M = Mats;
			for (int32 Cell : Cells)
			{
				if (M.IsValidIndex(Cell))
				{
					M[Cell] = TNumericLimits<uint8>::Max();
				}
			}
			NewHf = Chaos::FHeightFieldPtr(new Chaos::FHeightField(TArrayView<const uint16>(Raw), TArrayView<const uint8>(M), Rows, Cols, Chaos::FVec3(1)));
			NewHf->SetScale(HfScale);
		}
		FPhysScene* Scene = World->GetPhysicsScene();
		bool bOk = false;
		FPhysicsCommand::ExecuteWrite(Actor, [&](const FPhysicsActorHandle& A)
		{
			Chaos::FRigidBodyHandle_External& Api = A->GetGameThreadAPI();
			const Chaos::FImplicitObject* Cur = Api.GetGeometry();
			if (!Cur)
			{
				return;
			}
			if (!bSwapped)
			{
				OrigGeom = Chaos::FImplicitObjectPtr(const_cast<Chaos::FImplicitObject*>(Cur));
			}
			Chaos::FImplicitObjectPtr NewTop;
			if (!NewHf.IsValid())
			{
				NewTop = OrigGeom;
			}
			else
			{
				// The original shape is TImplicitObjectTransformed(heightfield, identity) (OnCreatePhysicsState). Chaos does not
				// export TAABB's methods that a new TImplicitObjectTransformed instantiation would need, so the copy is set as the
				// bare (scaled) heightfield, which is the same thing for an identity transform.
				const Chaos::FImplicitObject* Orig = OrigGeom.GetReference();
				using FTransformed = Chaos::TImplicitObjectTransformed<Chaos::FReal, 3>;
				bool bBadXf = false;
				auto Wrap = [this, &NewHf, &bBadXf](const Chaos::FImplicitObjectPtr& O) -> Chaos::FImplicitObjectPtr
				{
					const FTransformed* T = O.IsValid() ? O->template GetObject<FTransformed>() : nullptr;
					if (T && T->GetGeometry() == Src.GetReference())
					{
						bBadXf |= !T->GetTransform().Equals(Chaos::FRigidTransform3::Identity, 1e-6);
						return Chaos::FImplicitObjectPtr(NewHf.GetReference());
					}
					if (O.GetReference() == Src.GetReference())
					{
						return Chaos::FImplicitObjectPtr(NewHf.GetReference());
					}
					return O;   // simple / editor-only heightfields: unchanged
				};
				if (const Chaos::FImplicitObjectUnion* U = Orig->template GetObject<Chaos::FImplicitObjectUnion>())
				{
					TArray<Chaos::FImplicitObjectPtr> Objs;
					for (const Chaos::FImplicitObjectPtr& O : U->GetObjects())
					{
						Objs.Add(Wrap(O));
					}
					NewTop = Chaos::FImplicitObjectPtr(new Chaos::FImplicitObjectUnion(MoveTemp(Objs)));
				}
				else
				{
					NewTop = Wrap(OrigGeom);
				}
				if (bBadXf)
				{
					NewTop = nullptr;   // never expected for landscapes; keep the original rather than shift the ground
				}
			}
			if (!NewTop.IsValid())
			{
				return;
			}
			Api.SetGeometry(NewTop);
			Scene->UpdateActorInAccelerationStructure(A);
			bOk = true;
		});
		if (bOk)
		{
			bSwapped = NewHf.IsValid();
			HoleCount = Cells.Num();
			++Swaps;
			LastMs = (FPlatformTime::Seconds() - T0) * 1000.0;
			MaxMs = FMath::Max(MaxMs, LastMs);
		}
		return bOk;
	}
};

int32 ScanLandscapes(UWorld* World, TArray<FLand>& Out)
{
	Out.Reset();
	if (!World)
	{
		return 0;
	}
	for (TActorIterator<ALandscapeProxy> It(World); It; ++It)
	{
		ALandscapeProxy* P = *It;
		if (!P || P->CollisionComponents.Num() == 0)
		{
			continue;
		}
		const FTransform Xf = P->GetActorTransform();
		if (!Xf.GetRotation().Equals(FQuat::Identity, 1e-4))
		{
			UE_LOG(LogBRTerrain, Warning, TEXT("BRTERRAIN %s is rotated: not diggable"), *P->GetName());
			continue;
		}
		FLand L;
		L.Proxy = P;
#if WITH_EDITOR
		L.Label = P->GetActorLabel();
#else
		L.Label = P->GetName();
#endif
		L.Origin = Xf.GetLocation();
		L.QuadCm = Xf.GetScale3D().X;
		L.CompQuads = P->ComponentSizeQuads;
		L.QuadMin = FIntPoint(INT32_MAX, INT32_MAX);
		L.QuadMax = FIntPoint(INT32_MIN, INT32_MIN);
		for (ULandscapeHeightfieldCollisionComponent* C : P->CollisionComponents)
		{
			if (!C)
			{
				continue;
			}
			TSharedPtr<FHf> H = MakeShared<FHf>();
			H->Comp = C;
			H->Pos = C->GetComponentLocation();
			H->CellQuads = FMath::Max(1, FMath::RoundToInt(C->CollisionScale));
			H->BaseQuad = FIntPoint(FMath::RoundToInt((H->Pos.X - L.Origin.X) / L.QuadCm), FMath::RoundToInt((H->Pos.Y - L.Origin.Y) / L.QuadCm));
			H->Bind();
			L.CollScale = H->CellQuads;
			const int32 Size = C->CollisionSizeQuads * H->CellQuads;
			L.QuadMin.X = FMath::Min(L.QuadMin.X, H->BaseQuad.X);
			L.QuadMin.Y = FMath::Min(L.QuadMin.Y, H->BaseQuad.Y);
			L.QuadMax.X = FMath::Max(L.QuadMax.X, H->BaseQuad.X + Size);
			L.QuadMax.Y = FMath::Max(L.QuadMax.Y, H->BaseQuad.Y + Size);
			L.CompQuads = Size;
			L.HfByBase.Add(H->BaseQuad, L.Hfs.Num());
			L.Hfs.Add(H);
		}
		if (L.Hfs.Num() > 0)
		{
			Out.Add(MoveTemp(L));
		}
	}
	Out.Sort([](const FLand& A, const FLand& B) { return A.QuadCm < B.QuadCm; });
	for (int32 I = 0; I < Out.Num(); ++I)
	{
		Out[I].Slot = FMath::Min(I, 1);
		const FHf* H0 = Out[I].Hfs[0].Get();
		UE_LOG(LogBRTerrain, Display, TEXT("BRTERRAIN land %d %s: quad %.1f cm, quads [%d,%d]-[%d,%d], %d collision comps of %d quads (cell %d quads, %dx%d verts, scale %.3f %.3f %.5f), simple %d"),
		       I, *Out[I].Label, Out[I].QuadCm, Out[I].QuadMin.X, Out[I].QuadMin.Y, Out[I].QuadMax.X, Out[I].QuadMax.Y, Out[I].Hfs.Num(), Out[I].CompQuads,
		       H0->CellQuads, H0->Cols, H0->Rows, H0->HfScale.X, H0->HfScale.Y, H0->HfScale.Z,
		       H0->Comp.IsValid() ? H0->Comp->SimpleCollisionSizeQuads : -1);
	}
	return Out.Num();
}

namespace
{
FHf* BrtHfAt(const FLand& L, int32 Qx, int32 Qy)
{
	if (L.CompQuads <= 0)
	{
		return nullptr;
	}
	const FIntPoint Base(FMath::FloorToInt(static_cast<double>(Qx - L.QuadMin.X) / L.CompQuads) * L.CompQuads + L.QuadMin.X,
	                     FMath::FloorToInt(static_cast<double>(Qy - L.QuadMin.Y) / L.CompQuads) * L.CompQuads + L.QuadMin.Y);
	const int32* I = L.HfByBase.Find(Base);
	return I ? L.Hfs[*I].Get() : nullptr;
}
}

bool LandHeight(const FLand& L, const FVector2d& XY, double& OutZ)
{
	const double Qx = (XY.X - L.Origin.X) / L.QuadCm, Qy = (XY.Y - L.Origin.Y) / L.QuadCm;
	if (Qx < L.QuadMin.X || Qy < L.QuadMin.Y || Qx > L.QuadMax.X || Qy > L.QuadMax.Y)
	{
		return false;
	}
	const int32 Ix = FMath::Min(FMath::FloorToInt(Qx), L.QuadMax.X - 1), Iy = FMath::Min(FMath::FloorToInt(Qy), L.QuadMax.Y - 1);
	FHf* H = BrtHfAt(L, Ix, Iy);
	if (!H || !H->Bind())
	{
		return false;
	}
	const double Cx = (Qx - H->BaseQuad.X) / H->CellQuads, Cy = (Qy - H->BaseQuad.Y) / H->CellQuads;
	const int32 X = FMath::Clamp(FMath::FloorToInt(Cx), 0, H->Cols - 2), Y = FMath::Clamp(FMath::FloorToInt(Cy), 0, H->Rows - 2);
	const double Fx = FMath::Clamp(Cx - X, 0.0, 1.0), Fy = FMath::Clamp(Cy - Y, 0.0, 1.0);
	const double H0 = H->H(X, Y), H1 = H->H(X + 1, Y), H2 = H->H(X, Y + 1), H3 = H->H(X + 1, Y + 1);
	// Chaos heightfield cell triangles (0,1,3) and (0,3,2): diagonal from vertex 0 to vertex 3 (HeightField.h)
	const double Hl = Fx >= Fy ? H0 + Fx * (H1 - H0) + Fy * (H3 - H1) : H0 + Fy * (H2 - H0) + Fx * (H3 - H2);
	OutZ = H->Pos.Z + Hl * H->HfScale.Z;
	return true;
}

void HfsForQuads(const FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, TSet<int32>& Out)
{
	for (int32 I = 0; I < L.Hfs.Num(); ++I)
	{
		const FHf& H = *L.Hfs[I];
		const int32 Size = L.CompQuads;
		if (Q0.X < H.BaseQuad.X + Size && Q1.X > H.BaseQuad.X && Q0.Y < H.BaseQuad.Y + Size && Q1.Y > H.BaseQuad.Y)
		{
			Out.Add(I);
		}
	}
}

double ApplyHoles(FLand& L, const TSet<FIntPoint>& HoleQuads, const TSet<int32>& DirtyHfs, int32& OutSwaps)
{
	const double T0 = FPlatformTime::Seconds();
	ALandscapeProxy* P = L.Proxy.Get();
	UWorld* World = P ? P->GetWorld() : nullptr;
	for (int32 Hi : DirtyHfs)
	{
		if (!L.Hfs.IsValidIndex(Hi))
		{
			continue;
		}
		FHf& H = *L.Hfs[Hi];
		if (!H.Bind())
		{
			continue;
		}
		// a collision cell is a hole when every render quad in it is covered by a patch
		TSet<int32> Cells;
		const int32 Nc = H.Cols - 1;
		TMap<int32, int32> Count;
		for (const FIntPoint& Q : HoleQuads)
		{
			const int32 Lx = Q.X - H.BaseQuad.X, Ly = Q.Y - H.BaseQuad.Y;
			if (Lx < 0 || Ly < 0)
			{
				continue;
			}
			const int32 Cx = Lx / H.CellQuads, Cy = Ly / H.CellQuads;
			if (Cx >= Nc || Cy >= H.Rows - 1)
			{
				continue;
			}
			const int32 Cell = Cy * Nc + Cx;
			if (++Count.FindOrAdd(Cell) >= H.CellQuads * H.CellQuads)
			{
				Cells.Add(Cell);
			}
		}
		if (Cells.Num() == 0 && !H.bSwapped)
		{
			continue;
		}
		if (H.Swap(World, Cells))
		{
			++OutSwaps;
		}
	}
	return (FPlatformTime::Seconds() - T0) * 1000.0;
}

void RestoreHoles(FLand& L)
{
	ALandscapeProxy* P = L.Proxy.Get();
	UWorld* World = P ? P->GetWorld() : nullptr;
	for (TSharedPtr<FHf>& H : L.Hfs)
	{
		if (H->bSwapped)
		{
			H->Swap(World, TSet<int32>());
		}
	}
}

FString HfStats(const FLand& L)
{
	int32 NSw = 0, NSwaps = 0, NHoles = 0;
	double MaxMs = 0.0, LastMs = 0.0;
	for (const TSharedPtr<FHf>& H : L.Hfs)
	{
		NSw += H->bSwapped ? 1 : 0;
		NSwaps += H->Swaps;
		NHoles += H->HoleCount;
		MaxMs = FMath::Max(MaxMs, H->MaxMs);
		LastMs = H->Swaps > 0 ? H->LastMs : LastMs;
	}
	return FString::Printf(TEXT("%s: %d comps holed (%d cells), %d swaps, last %.3f ms, max %.3f ms"), *L.Label, NSw, NHoles, NSwaps, LastMs, MaxMs);
}

double TestHole(FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, bool bOn)
{
	TSet<FIntPoint> Quads;
	if (bOn)
	{
		for (int32 Y = Q0.Y; Y < Q1.Y; ++Y)
		{
			for (int32 X = Q0.X; X < Q1.X; ++X)
			{
				Quads.Add(FIntPoint(X, Y));
			}
		}
	}
	TSet<int32> Dirty;
	HfsForQuads(L, Q0, Q1, Dirty);
	int32 Swaps = 0;
	return ApplyHoles(L, Quads, Dirty, Swaps);
}

// ─── render hole mask ───────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
void BrtUpload(FLand& L, const FIntRect& R)
{
	UTextureRenderTarget2D* Rt = L.Mask.Get();
	if (!Rt || R.Area() <= 0 || L.MaskCpu.Num() != L.MaskSize.X * L.MaskSize.Y)
	{
		return;
	}
	FTextureRenderTargetResource* Res = Rt->GameThread_GetRenderTargetResource();
	if (!Res)
	{
		return;
	}
	TArray<uint8> Data;
	Data.SetNumUninitialized(R.Area());
	for (int32 Y = 0; Y < R.Height(); ++Y)
	{
		FMemory::Memcpy(&Data[Y * R.Width()], &L.MaskCpu[(R.Min.Y + Y) * L.MaskSize.X + R.Min.X], R.Width());
	}
	const FUpdateTextureRegion2D Region(R.Min.X, R.Min.Y, 0, 0, R.Width(), R.Height());
	const uint32 Pitch = R.Width();
	ENQUEUE_RENDER_COMMAND(BRTerrainMask)([Res, Region, Pitch, Data = MoveTemp(Data)](FRHICommandListImmediate& RHICmdList)
	{
		FRHITexture* Tex = Res->GetRenderTargetTexture();
		if (Tex)
		{
			RHICmdList.UpdateTexture2D(Tex, 0, Region, Pitch, Data.GetData());
		}
	});
}
}

void WriteMask(FLand& L, const FIntPoint& Q0, const FIntPoint& Q1, uint8 V)
{
	if (L.MaskSize.X <= 0 || L.MaskCpu.Num() != L.MaskSize.X * L.MaskSize.Y)
	{
		return;
	}
	FIntRect R(Q0 - L.MaskOrigin, Q1 - L.MaskOrigin);
	R.Clip(FIntRect(0, 0, L.MaskSize.X, L.MaskSize.Y));
	if (R.Area() <= 0)
	{
		return;
	}
	for (int32 Y = R.Min.Y; Y < R.Max.Y; ++Y)
	{
		FMemory::Memset(&L.MaskCpu[Y * L.MaskSize.X + R.Min.X], V, R.Width());
	}
	BrtUpload(L, R);
}

void ClearMask(FLand& L)
{
	if (L.MaskCpu.Num() == 0)
	{
		return;
	}
	FMemory::Memzero(L.MaskCpu.GetData(), L.MaskCpu.Num());
	BrtUpload(L, FIntRect(0, 0, L.MaskSize.X, L.MaskSize.Y));
}
}
