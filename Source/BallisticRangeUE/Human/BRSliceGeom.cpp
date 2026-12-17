// W7 SLICE: see BRSliceGeom.h.
#include "Human/BRSliceGeom.h"

#include "CompGeom/PolygonTriangulation.h"
#include "ConstrainedDelaunay2.h"
#include "Curve/GeneralPolygon2.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/DynamicMeshOverlay.h"
#include "DynamicMeshEditor.h"
#include "HAL/PlatformTime.h"
#include "Math/RandomStream.h"
#include "Operations/MeshPlaneCut.h"
#include "Async/ParallelFor.h"   // W12 STUTTER
#include "HAL/IConsoleManager.h"   // W12 STUTTER

static TAutoConsoleVariable<int32> CVarSliceParallelCapTex(TEXT("br.slice.ParallelCapTex"), 1,
	TEXT("W12 STUTTER: 1 = the katana cut-face texture tissue pass runs its rows in parallel (same pixels, ~5x shorter worker time); 0 = one thread (W11)."));

using namespace UE::Geometry;

DEFINE_LOG_CATEGORY_STATIC(LogBRSliceGeom, Log, All);   // W11 FLOAT: cap diagnostics

namespace BRSliceGeom
{
	namespace
	{
		FColor Mix(const FColor& A, const FColor& B, float T)
		{
			return FColor(uint8(FMath::Lerp<float>(A.R, B.R, T)), uint8(FMath::Lerp<float>(A.G, B.G, T)), uint8(FMath::Lerp<float>(A.B, B.B, T)), 255);
		}
		float Hash(int32 X, int32 Y, uint32 S)
		{
			uint32 H = uint32(X) * 374761393u + uint32(Y) * 668265263u + S * 2246822519u;
			H = (H ^ (H >> 13)) * 1274126177u;
			return float((H ^ (H >> 16)) & 0xffff) / 65535.f;
		}
		// smooth value noise on a grid of CellCm
		float Noise(float X, float Y, uint32 S)
		{
			const int32 Ix = FMath::FloorToInt(X), Iy = FMath::FloorToInt(Y);
			const float Fx = X - Ix, Fy = Y - Iy;
			const float Sx = Fx * Fx * (3 - 2 * Fx), Sy = Fy * Fy * (3 - 2 * Fy);
			return FMath::Lerp(FMath::Lerp(Hash(Ix, Iy, S), Hash(Ix + 1, Iy, S), Sx), FMath::Lerp(Hash(Ix, Iy + 1, S), Hash(Ix + 1, Iy + 1, S), Sx), Sy);
		}

		/** Relief (cm, + proud) of the cut face: bone stands slightly proud, muscle fibres, vessel lumens dimpled, bowel loops domed. */
		float TissueHeight(FName Tissue, float X, float Y, uint32 S)
		{
			const FString T = Tissue.ToString();
			const float N2 = Noise(X * 6.f, Y * 6.f, S + 7), N1 = Noise(X * 1.7f, Y * 1.7f, S);
			if (T == TEXT("cortical") || T == TEXT("rib")) return 0.22f + 0.02f * N2;
			if (T == TEXT("cancellous")) return 0.10f + 0.05f * N2;
			if (T == TEXT("marrow")) return -0.06f + 0.02f * N2;
			if (T == TEXT("artery") || T == TEXT("vein")) return -0.12f;
			if (T == TEXT("muscle") || T == TEXT("other")) return 0.05f * Noise(X * 14.f, Y * 2.2f, S + 5) + 0.03f * N1;
			if (T == TEXT("fat")) return -0.03f + 0.015f * N2;
			if (T == TEXT("lung")) return 0.04f * Noise(X * 9.f, Y * 9.f, S + 3) - 0.04f;
			if (T == TEXT("liver") || T == TEXT("spleen") || T == TEXT("kidney") || T == TEXT("heart")) return 0.025f * N2;
			if (T == TEXT("skin")) return 0.f;
			return 0.03f * N2;
		}

		/** Colour of the cut face of one tissue at plane position (Xcm, Ycm). Medical-illustration palette (Gray's / Netter-like). */
		FColor TissueColor(FName Tissue, FName Structure, float X, float Y, uint32 S)
		{
			const FString T = Tissue.ToString();
			const float N1 = Noise(X * 1.7f, Y * 1.7f, S), N2 = Noise(X * 6.f, Y * 6.f, S + 7);
			if (T == TEXT("skin")) return Mix(FColor(222, 178, 150, 255), FColor(196, 140, 118, 255), N1);
			if (T == TEXT("fat")) return Mix(FColor(238, 206, 96, 255), FColor(226, 184, 70, 255), N2);
			if (T == TEXT("cortical") || T == TEXT("rib")) return Mix(FColor(236, 230, 212, 255), FColor(214, 204, 182, 255), N2);
			if (T == TEXT("cancellous")) return Mix(FColor(204, 150, 132, 255), FColor(224, 188, 160, 255), N2 > 0.5f ? 1.f : 0.f);
			if (T == TEXT("marrow")) return Mix(FColor(228, 182, 98, 255), FColor(206, 140, 80, 255), N1);
			if (T == TEXT("lung"))
			{
				const float Sp = Noise(X * 9.f, Y * 9.f, S + 3);   // spongy alveolar speckle
				return Mix(FColor(228, 150, 160, 255), FColor(196, 108, 124, 255), Sp > 0.55f ? 0.8f : N1 * 0.4f);
			}
			if (T == TEXT("heart")) return Mix(FColor(140, 36, 40, 255), FColor(112, 24, 30, 255), N2);
			if (T == TEXT("liver")) return Mix(FColor(96, 34, 26, 255), FColor(78, 26, 22, 255), N2);
			if (T == TEXT("spleen")) return Mix(FColor(88, 30, 48, 255), FColor(66, 22, 40, 255), N2);
			if (T == TEXT("kidney")) return Mix(FColor(122, 48, 40, 255), FColor(92, 34, 30, 255), N1);
			if (T == TEXT("stomach")) return Mix(FColor(200, 118, 108, 255), FColor(170, 90, 84, 255), N2);
			if (T == TEXT("brain") || T == TEXT("brainstem"))
			{
				const float G = Noise(X * 2.5f, Y * 2.5f, S + 11);   // gyri: pale grey cortex ribbons / white matter
				return Mix(FColor(214, 186, 178, 255), FColor(238, 224, 214, 255), FMath::Abs(G - 0.5f) < 0.12f ? 1.f : 0.f);
			}
			if (T == TEXT("cord")) return FColor(236, 224, 200, 255);
			if (T == TEXT("csf")) return FColor(214, 206, 214, 255);
			if (T == TEXT("artery")) return Mix(FColor(176, 52, 52, 255), FColor(130, 20, 24, 255), N2);
			if (T == TEXT("vein")) return Mix(FColor(96, 44, 84, 255), FColor(70, 30, 66, 255), N2);
			if (T == TEXT("cartilage")) return FColor(176, 204, 214, 255);
			if (T == TEXT("bowel"))
			{
				// intestinal loops: a packing of cut tubes (wall pink-tan, dark lumen, glistening serosa) in yellow mesenteric fat
				const float Cell = 2.2f;
				const int32 Cx = FMath::FloorToInt(X / Cell), Cy = FMath::FloorToInt(Y / Cell);
				float Best = 1e9f;
				float BestR = 1.f;
				for (int32 Dy = -1; Dy <= 1; ++Dy)
				{
					for (int32 Dx = -1; Dx <= 1; ++Dx)
					{
						const float Px = (Cx + Dx + 0.2f + 0.6f * Hash(Cx + Dx, Cy + Dy, S)) * Cell;
						const float Py = (Cy + Dy + 0.2f + 0.6f * Hash(Cx + Dx, Cy + Dy, S + 1)) * Cell;
						const float R = Cell * (0.36f + 0.12f * Hash(Cx + Dx, Cy + Dy, S + 2));
						const float D = FMath::Sqrt(FMath::Square(X - Px) + FMath::Square(Y - Py)) / R;
						if (D < Best) { Best = D; BestR = R; }
					}
				}
				if (Best < 0.45f) return Mix(FColor(120, 52, 44, 255), FColor(84, 36, 30, 255), N2);       // lumen / content
				if (Best < 1.0f) return Mix(FColor(226, 150, 134, 255), FColor(204, 118, 104, 255), N1);   // wall
				return Mix(FColor(232, 198, 110, 255), FColor(214, 168, 84, 255), N2);                     // mesentery fat
			}
			// muscle (default fill): red with fibre striation + fascia lines
			{
				const float Fib = Noise(X * 14.f, Y * 2.2f, S + 5);
				FColor C = Mix(FColor(168, 52, 46, 255), FColor(138, 36, 34, 255), Fib);
				if (N1 > 0.8f) C = Mix(C, FColor(224, 196, 176, 255), 0.5f);   // perimysium
				return T == TEXT("other") ? Mix(C, FColor(214, 140, 126, 255), 0.35f) : C;
			}
		}
	}

	void Run(const FJobIn& In, FJobOut& Out)
	{
		const double T0 = FPlatformTime::Seconds();
		Out = FJobOut();
		BRGore::FPosedMeshOpts Opt;
		TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Skin = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
		if (!BRGore::BuildPosedMesh(In.SkinIn, *Skin, Opt) || Skin->TriangleCount() == 0)
		{
			Out.Why = TEXT("no posed skin");
			return;
		}
		FDynamicMesh3 Rest;
		bool bRest = false;
		if (In.RestIn.Num() > 0)
		{
			BRGore::FPosedMeshOpts O2;
			O2.bWeld = false;
			bRest = BRGore::BuildPosedMesh(In.RestIn, Rest, O2) && Rest.TriangleCount() > 0;
		}
		const double TPosed = FPlatformTime::Seconds();   // W11 FLOAT diagnostics
		// the cut: keep the far side. FMeshPlaneCut removes the +N side, so cut with -FarN.
		const FVector3d P = In.PlaneP;
		const FVector3d N = In.FarN.GetSafeNormal();
		{
			int32 BoundaryBefore = 0;
			for (int32 E : Skin->EdgeIndicesItr()) { if (Skin->IsBoundaryEdge(E)) { ++BoundaryBefore; } }
			const int32 TrisBefore = Skin->TriangleCount();
			FMeshPlaneCut Cut(Skin.Get(), P, -N);
			Cut.UVScaleFactor = 1.f / 50.f;
			if (!Cut.Cut())
			{
				Out.Why = TEXT("plane cut failed");
				return;
			}
			// own cap: chain the boundary edges that lie on the plane into loops, ear-clip each (FMeshPlaneCut::HoleFill returned a
			// polygon with zero triangles on these welded limb meshes)
			FString LoopInfo;
			int32 NPlane = 0, NOdd = 0;   // W11 FLOAT diagnostics
			TArray<int32> Cap;
			{
				FVector3d U0v = FVector3d::CrossProduct(N, FVector3d::ZAxisVector);
				if (U0v.SquaredLength() < 0.05) { U0v = FVector3d::CrossProduct(N, FVector3d::XAxisVector); }
				U0v.Normalize();
				const FVector3d V0v = FVector3d::CrossProduct(N, U0v).GetSafeNormal();
				TMap<int32, TArray<int32>> Adj;
				for (int32 E : Skin->EdgeIndicesItr())
				{
					if (!Skin->IsBoundaryEdge(E)) { continue; }
					const FIndex2i Ev = Skin->GetEdgeV(E);
					if (FMath::Abs((Skin->GetVertex(Ev.A) - P).Dot(N)) > 2e-3 || FMath::Abs((Skin->GetVertex(Ev.B) - P).Dot(N)) > 2e-3) { continue; }
					Adj.FindOrAdd(Ev.A).Add(Ev.B);
					Adj.FindOrAdd(Ev.B).Add(Ev.A);
				}
				for (const TPair<int32, TArray<int32>>& KV : Adj) { NPlane += KV.Value.Num(); NOdd += KV.Value.Num() != 2 ? 1 : 0; }
				TSet<int32> Used;
				for (const TPair<int32, TArray<int32>>& KV : Adj)
				{
					if (Used.Contains(KV.Key)) { continue; }
					TArray<int32> Loop;
					int32 Cur = KV.Key, Prev = -1;
					while (Cur != -1 && !Used.Contains(Cur))
					{
						Used.Add(Cur);
						Loop.Add(Cur);
						int32 Next = -1;
						for (int32 Nb : Adj[Cur]) { if (Nb != Prev && !Used.Contains(Nb)) { Next = Nb; break; } }
						Prev = Cur;
						Cur = Next;
					}
					if (Loop.Num() < 3) { continue; }
					TArray<FVector2d> Pts;
					for (int32 V : Loop)
					{
						const FVector3d Q = Skin->GetVertex(V) - P;
						Pts.Add(FVector2d(Q.Dot(U0v), Q.Dot(V0v)));
					}
					TArray<FIndex3i> Tris;
					PolygonTriangulation::TriangulateSimplePolygon<double>(Pts, Tris, true);
					LoopInfo += FString::Printf(TEXT(" loop%d->%d tris"), Loop.Num(), Tris.Num());
					{
						// W11 FLOAT diagnostics: is the chain closed, how much of its area did the ear-clip cover
						double Ap = 0.0, At = 0.0;
						for (int32 I = 0; I < Pts.Num(); ++I) { const FVector2d& A0 = Pts[I]; const FVector2d& A1 = Pts[(I + 1) % Pts.Num()]; Ap += A0.X * A1.Y - A1.X * A0.Y; }
						for (const FIndex3i& Tr : Tris) { At += FMath::Abs((Pts[Tr.B] - Pts[Tr.A]).X * (Pts[Tr.C] - Pts[Tr.A]).Y - (Pts[Tr.C] - Pts[Tr.A]).X * (Pts[Tr.B] - Pts[Tr.A]).Y) * 0.5; }
						const bool bClosedLoop = Adj[Loop.Last()].Contains(Loop[0]);
						LoopInfo += FString::Printf(TEXT("%s area %.1f/%.1f cm2;"), bClosedLoop ? TEXT("") : TEXT(" OPEN"), At, FMath::Abs(Ap) * 0.5);
					}
					for (const FIndex3i& Tr : Tris)
					{
						int32 A = Loop[Tr.A], B2 = Loop[Tr.B], C2 = Loop[Tr.C];
						const FVector3d Nr = (Skin->GetVertex(B2) - Skin->GetVertex(A)).Cross(Skin->GetVertex(C2) - Skin->GetVertex(A));
						if (Nr.Dot(-N) < 0.0) { Swap(B2, C2); }
						const int32 T = Skin->AppendTriangle(A, B2, C2);
						if (T >= 0)
						{
							Skin->Attributes()->GetMaterialID()->SetValue(T, In.CapSlot);
							Cap.Add(T);
						}
					}
				}
			}
			{
				const FVector3d Ctr = Skin->GetBounds().Center();
				int32 NOut = 0, NSkinOut = 0, NSkin = 0;
				for (int32 T : Cap) { NOut += Skin->GetTriNormal(T).Dot(Skin->GetTriCentroid(T) - Ctr) > 0.0 ? 1 : 0; }
				for (int32 T : Skin->TriangleIndicesItr()) { if (Skin->Attributes()->GetMaterialID()->GetValue(T) != In.CapSlot) { ++NSkin; NSkinOut += Skin->GetTriNormal(T).Dot(Skin->GetTriCentroid(T) - Ctr) > 0.0 ? 1 : 0; } }
				UE_LOG(LogBRSliceGeom, Log, TEXT("BRSLICE geom cap: %d plane boundary edges, %d verts of degree != 2, %d cap tris, %d facing out (skin %d of %d), N.(centre-P) %.1f, posed %.1f ms (%d tris before the cut), cut+cap %.1f ms:%s"), NPlane / 2, NOdd, Cap.Num(), NOut, NSkinOut, NSkin,
				       N.Dot(Ctr - P), (TPosed - T0) * 1000.0, TrisBefore, (FPlatformTime::Seconds() - TPosed) * 1000.0, *LoopInfo);
			}
			if (Cap.Num() == 0)
			{
				Out.Why = FString::Printf(TEXT("no cap (open loops): skin %d tris, %d boundary edges before, after cut %d tris,%s"), TrisBefore, BoundaryBefore, Skin->TriangleCount(), *LoopInfo);
				return;
			}
			Out.CapTris = Cap.Num();
			FVector3d U = FVector3d::CrossProduct(N, FVector3d::ZAxisVector);
			if (U.SquaredLength() < 0.05) { U = FVector3d::CrossProduct(N, FVector3d::XAxisVector); }
			U.Normalize();
			const FVector3d V = FVector3d::CrossProduct(N, U).GetSafeNormal();
			double U0 = 1e9, U1 = -1e9, V0 = 1e9, V1 = -1e9;
			for (int32 T : Cap)
			{
				const FIndex3i Tv = Skin->GetTriangle(T);
				for (int32 K = 0; K < 3; ++K)
				{
					const FVector3d Q = Skin->GetVertex(Tv[K]) - P;
					U0 = FMath::Min(U0, Q.Dot(U)); U1 = FMath::Max(U1, Q.Dot(U));
					V0 = FMath::Min(V0, Q.Dot(V)); V1 = FMath::Max(V1, Q.Dot(V));
				}
			}
			U0 -= 0.3; V0 -= 0.3; U1 += 0.3; V1 += 0.3;
			const double EU = U1 - U0, EV = V1 - V0;
			Out.W = FMath::Clamp(FMath::CeilToInt(EU / In.TexelCm), 16, In.MaxRes);
			Out.H = FMath::Clamp(FMath::CeilToInt(EV / In.TexelCm), 16, In.MaxRes);
			Out.CapMin = P + U * U0 + V * V0;
			Out.CapMax = P + U * U1 + V * V1;
			// cap attributes: UV planar over the texture rectangle, normal facing the body (-N), neutral tangents / colours
			FDynamicMeshAttributeSet* At = Skin->Attributes();
			auto SetUV = [&](int32 T)
			{
				const FIndex3i Tv = Skin->GetTriangle(T);
				for (int32 L = 0; L < At->NumUVLayers(); ++L)
				{
					FDynamicMeshUVOverlay* Ov = At->GetUVLayer(L);
					FIndex3i E;
					for (int32 K = 0; K < 3; ++K)
					{
						const FVector3d Q = Skin->GetVertex(Tv[K]) - P;
						E[K] = Ov->AppendElement(FVector2f(float((Q.Dot(U) - U0) / EU), float((Q.Dot(V) - V0) / EV)));
					}
					Ov->SetTriangle(T, E);
				}
				for (int32 L = 0; L < At->NumNormalLayers(); ++L)
				{
					FDynamicMeshNormalOverlay* Ov = At->GetNormalLayer(L);
					const FVector3f Val = FVector3f(L == 0 ? -N : (L == 1 ? U : V));
					FIndex3i E;
					for (int32 K = 0; K < 3; ++K) { E[K] = Ov->AppendElement(Val); }
					Ov->SetTriangle(T, E);
				}
				if (At->HasPrimaryColors())
				{
					FDynamicMeshColorOverlay* Ov = At->PrimaryColors();
					FIndex3i E;
					for (int32 K = 0; K < 3; ++K) { E[K] = Ov->AppendElement(FVector4f(1, 1, 1, 1)); }
					Ov->SetTriangle(T, E);
				}
			};
			for (int32 T : Cap)
			{
				SetUV(T);
			}
			// survivor cap: same triangles, flipped, facing +N
			{
				TSharedPtr<FDynamicMesh3, ESPMode::ThreadSafe> Sc = MakeShared<FDynamicMesh3, ESPMode::ThreadSafe>();
				Sc->EnableAttributes();
				FDynamicMeshAttributeSet* A2 = Sc->Attributes();
				A2->SetNumUVLayers(1);
				FDynamicMeshUVOverlay* Uv = A2->GetUVLayer(0);
				FDynamicMeshNormalOverlay* Nr = A2->PrimaryNormals();
				A2->EnableMaterialID();
				for (int32 T : Cap)
				{
					const FIndex3i Tv = Skin->GetTriangle(T);
					int32 Vi[3];
					FVector2f Uvs[3];
					for (int32 K = 0; K < 3; ++K)
					{
						const FVector3d Q = Skin->GetVertex(Tv[K]);
						Vi[K] = Sc->AppendVertex(Q);
						const FVector3d D = Q - P;
						Uvs[K] = FVector2f(float((D.Dot(U) - U0) / EU), float((D.Dot(V) - V0) / EV));
					}
					const int32 Nt = Sc->AppendTriangle(Vi[0], Vi[2], Vi[1]);
					if (Nt < 0) { continue; }
					FIndex3i Eu, En;
					const int32 Order[3] = { 0, 2, 1 };
					for (int32 K = 0; K < 3; ++K)
					{
						Eu[K] = Uv->AppendElement(Uvs[Order[K]]);
						En[K] = Nr->AppendElement(FVector3f(N));
					}
					Uv->SetTriangle(Nt, Eu);
					Nr->SetTriangle(Nt, En);
					A2->GetMaterialID()->SetValue(Nt, 0);
				}
				Out.SurvivorCap = Sc;
				// W11 FLOAT: the stump cap (a flipped copy of the piece cap, which was wound inward) faced INTO the body too: back-face
				// culled, the player looked into an open neck / trouser leg. Turn it out of the stump (+N); br.slice.StumpCapOut 0 = old.
				int32 NScOut = 0, NScFlip = 0;
				for (int32 T : Sc->TriangleIndicesItr())
				{
					if (Sc->GetTriNormal(T).Dot(N) > 0.0) { ++NScOut; }
					else if (In.bStumpCapOut && Sc->ReverseTriOrientation(T) == EMeshResult::Ok) { ++NScFlip; }
				}
				UE_LOG(LogBRSliceGeom, Log, TEXT("BRSLICE geom stump cap: %d of %d tris were wound out of the stump, %d turned"), NScOut, Sc->TriangleCount(), NScFlip);
			}
			// W11 FLOAT: the piece's own cap was wound with (B-A)x(C-A) against -N, but FDynamicMesh3 (UE, left-handed) takes the
			// opposite cross product as the triangle normal: every severed piece's cap faced INTO the piece and was back-face
			// culled -- a katana-severed head showed its hollow face shell from the neck, limbs an open sleeve. The stump cap
			// (a flipped copy, built above) is unchanged. br.slice.PieceCapOut 0 = old.
			if (In.bPieceCapOut)
			{
				int32 NFlip = 0;
				for (int32 T : Cap)
				{
					if (Skin->GetTriNormal(T).Dot(-N) < 0.0 && Skin->ReverseTriOrientation(T) == EMeshResult::Ok)
					{
						++NFlip;
					}
				}
				UE_LOG(LogBRSliceGeom, Log, TEXT("BRSLICE geom piece cap: %d of %d tris turned to face out of the piece"), NFlip, Cap.Num());
			}
			// cap texture: coverage by rasterising the cap triangles, distance to the rim, tissue by the anatomy at each texel
			const int32 W = Out.W, H = Out.H;
			TArray<uint8> Cov;
			Cov.Init(0, W * H);
			for (int32 T : Cap)
			{
				const FIndex3i Tv = Skin->GetTriangle(T);
				FVector2d Q[3];
				for (int32 K = 0; K < 3; ++K)
				{
					const FVector3d D = Skin->GetVertex(Tv[K]) - P;
					Q[K] = FVector2d((D.Dot(U) - U0) / EU * W, (D.Dot(V) - V0) / EV * H);
				}
				const int32 X0 = FMath::Max(0, FMath::FloorToInt(FMath::Min3(Q[0].X, Q[1].X, Q[2].X)));
				const int32 X1 = FMath::Min(W - 1, FMath::CeilToInt(FMath::Max3(Q[0].X, Q[1].X, Q[2].X)));
				const int32 Y0 = FMath::Max(0, FMath::FloorToInt(FMath::Min3(Q[0].Y, Q[1].Y, Q[2].Y)));
				const int32 Y1 = FMath::Min(H - 1, FMath::CeilToInt(FMath::Max3(Q[0].Y, Q[1].Y, Q[2].Y)));
				const double Den = (Q[1].Y - Q[2].Y) * (Q[0].X - Q[2].X) + (Q[2].X - Q[1].X) * (Q[0].Y - Q[2].Y);
				if (FMath::Abs(Den) < 1e-9) { continue; }
				for (int32 Y = Y0; Y <= Y1; ++Y)
				{
					for (int32 X = X0; X <= X1; ++X)
					{
						const double Px = X + 0.5, Py = Y + 0.5;
						const double A = ((Q[1].Y - Q[2].Y) * (Px - Q[2].X) + (Q[2].X - Q[1].X) * (Py - Q[2].Y)) / Den;
						const double B = ((Q[2].Y - Q[0].Y) * (Px - Q[2].X) + (Q[0].X - Q[2].X) * (Py - Q[2].Y)) / Den;
						if (A >= -0.02 && B >= -0.02 && 1.0 - A - B >= -0.02) { Cov[Y * W + X] = 1; }
					}
				}
			}
			// chamfer distance (texels) to the nearest uncovered texel
			TArray<float> Dist;
			Dist.Init(1e6f, W * H);
			for (int32 I = 0; I < W * H; ++I) { if (!Cov[I]) { Dist[I] = 0.f; } }
			for (int32 Y = 0; Y < H; ++Y)
				for (int32 X = 0; X < W; ++X)
				{
					float& D = Dist[Y * W + X];
					if (X > 0) D = FMath::Min(D, Dist[Y * W + X - 1] + 1.f);
					if (Y > 0) D = FMath::Min(D, Dist[(Y - 1) * W + X] + 1.f);
					if (X > 0 && Y > 0) D = FMath::Min(D, Dist[(Y - 1) * W + X - 1] + 1.414f);
					if (X + 1 < W && Y > 0) D = FMath::Min(D, Dist[(Y - 1) * W + X + 1] + 1.414f);
				}
			for (int32 Y = H - 1; Y >= 0; --Y)
				for (int32 X = W - 1; X >= 0; --X)
				{
					float& D = Dist[Y * W + X];
					if (X + 1 < W) D = FMath::Min(D, Dist[Y * W + X + 1] + 1.f);
					if (Y + 1 < H) D = FMath::Min(D, Dist[(Y + 1) * W + X] + 1.f);
					if (X + 1 < W && Y + 1 < H) D = FMath::Min(D, Dist[(Y + 1) * W + X + 1] + 1.414f);
					if (X > 0 && Y + 1 < H) D = FMath::Min(D, Dist[(Y + 1) * W + X - 1] + 1.414f);
				}
			const FVector NW = In.LeaderToWorld.TransformVectorNoScale(FVector(N));
			const FVector UW = In.LeaderToWorld.TransformVectorNoScale(FVector(U)), VW = In.LeaderToWorld.TransformVectorNoScale(FVector(V));
			const FVector PW = In.LeaderToWorld.TransformPosition(FVector(P));
			Out.Pix.Init(FColor(120, 20, 20, 255), W * H);
			TArray<float> Hgt;
			Hgt.Init(0.f, W * H);
			const float Texel = float(EU / W);
			// W12 STUTTER: the tissue pass (one anatomy query per covered texel, ~100 of the 174 ms worker time per MetaHuman cut,
			// wave11/float) runs its rows in parallel: each row writes only its own texels and every helper is a pure function of
			// (texel, seed), so the pixels are the same. br.slice.ParallelCapTex 0 = one thread (W11).
			auto TissueRow = [&](int32 Y)
			{
				TArray<FBRAnatInterval> Iv;
				for (int32 X = 0; X < W; ++X)
				{
					const int32 I = Y * W + X;
					if (!Cov[I]) { Out.Pix[I] = FColor(0, 0, 0, 0); continue; }
					const float Dcm = Dist[I] * Texel;
					const float Ucm = float(U0 + (X + 0.5) / W * EU), Vcm = float(V0 + (Y + 0.5) / H * EV);
					FName Tis = TEXT("muscle"), Str;
					if (Dcm < In.SkinCm) { Out.Pix[I] = TissueColor(TEXT("skin"), NAME_None, Ucm, Vcm, In.Seed); continue; }
					if (Dcm < In.SkinCm + In.FatCm)
					{
						FColor Fc = TissueColor(TEXT("fat"), NAME_None, Ucm, Vcm, In.Seed);
						const float Edge = FMath::Clamp(1.f - (Dcm - In.SkinCm) / 0.3f, 0.f, 1.f);   // blood film pooled in the cut edge
						Out.Pix[I] = Mix(Fc, FColor(110, 16, 18, 255), 0.55f * Edge);
						Hgt[I] = TissueHeight(TEXT("fat"), Ucm, Vcm, In.Seed);
						continue;
					}
					const FVector Pt = PW + UW * float(Ucm) + VW * float(Vcm);
					Iv.Reset();
					In.Anatomy.Query(Pt - NW * 0.02f, NW, 0.04f, Iv);
					int32 BestPri = -1;
					for (const FBRAnatInterval& A : Iv)
					{
						if (A.Priority > BestPri) { BestPri = A.Priority; Tis = A.Tissue; Str = A.Structure; }
					}
					if (BestPri >= 0 && Tis == TEXT("other") && Str.ToString().StartsWith(TEXT("thorax"))) { Tis = TEXT("other"); }
					Out.Pix[I] = TissueColor(Tis, Str, Ucm, Vcm, In.Seed);
					Hgt[I] = TissueHeight(Tis, Ucm, Vcm, In.Seed);
				}
			};
			if (CVarSliceParallelCapTex.GetValueOnAnyThread() != 0)
			{
				ParallelFor(H, TissueRow);
			}
			else
			{
				for (int32 Y = 0; Y < H; ++Y)
				{
					TissueRow(Y);
				}
			}
			// relief -> tangent-space normal map (finite differences of the height, texel size in cm)
			Out.NormPix.Init(FColor(128, 128, 255, 255), W * H);
			for (int32 Y = 1; Y + 1 < H; ++Y)
			{
				for (int32 X = 1; X + 1 < W; ++X)
				{
					const float Dx = (Hgt[Y * W + X + 1] - Hgt[Y * W + X - 1]) / (2.f * Texel);
					const float Dy = (Hgt[(Y + 1) * W + X] - Hgt[(Y - 1) * W + X]) / (2.f * Texel);
					FVector3f Nn(-Dx * 3.f, -Dy * 3.f, 1.f);   // x3: exaggerate so the relief reads at this scale
					Nn.Normalize();
					Out.NormPix[Y * W + X] = FColor(uint8(Nn.X * 127.5f + 127.5f), uint8(Nn.Y * 127.5f + 127.5f), uint8(Nn.Z * 127.5f + 127.5f), 255);
				}
			}
			(void)Cut;
		}
		const double TTex = FPlatformTime::Seconds();   // W11 FLOAT diagnostics
		Out.VolCm3 = BRGore::VolumeArea(*Skin).X;
		const double TVol = FPlatformTime::Seconds();
		if (bRest)
		{
			FMeshPlaneCut Cut2(&Rest, P, -N);
			Cut2.Cut();
			if (Rest.TriangleCount() > 0)
			{
				FDynamicMeshEditor Ed(Skin.Get());
				FMeshIndexMappings Map;
				Ed.AppendMesh(&Rest, Map);
			}
		}
		Out.Severed = Skin;
		Out.SeveredTris = Skin->TriangleCount();
		Out.bOk = true;
		Out.WorkerMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		UE_LOG(LogBRSliceGeom, Log, TEXT("BRSLICE geom done: %.1f ms total (to the end of the cap texture %.1f, volume %.1f, rest cut + append %.1f), %d piece tris, rest %d tris"), Out.WorkerMs,
		       (TTex - T0) * 1000.0, (TVol - TTex) * 1000.0, (FPlatformTime::Seconds() - TVol) * 1000.0, Out.SeveredTris, bRest ? Rest.TriangleCount() : 0);   // W11 FLOAT diagnostics
	}

	void BuildBowelLoop(FDynamicMesh3& M, double LenCm, double RadiusCm, uint32 Seed, int32 MatId)
	{
		M.Clear();
		M.EnableAttributes();
		FDynamicMeshAttributeSet* At = M.Attributes();
		At->SetNumUVLayers(1);
		At->EnableMaterialID();
		FDynamicMeshUVOverlay* Uv = At->GetUVLayer(0);
		FDynamicMeshNormalOverlay* Nr = At->PrimaryNormals();
		FRandomStream Rs(static_cast<int32>(Seed) + 1);
		const int32 Seg = FMath::Clamp(int32(LenCm / 1.2), 12, 80), Ring = 12;
		const double Ph = Rs.FRand() * 6.28, Fr = 2.2 + Rs.FRand() * 1.5, Amp = RadiusCm * (2.0 + Rs.FRand() * 2.0);
		TArray<FVector3d> C;
		for (int32 I = 0; I <= Seg; ++I)
		{
			const double S = double(I) / Seg;
			C.Add(FVector3d(S * LenCm - LenCm * 0.5, Amp * FMath::Sin(S * 6.28 * Fr + Ph), Amp * 0.7 * FMath::Cos(S * 6.28 * Fr * 0.8 + Ph)));
		}
		TArray<int32> Vtx;
		TArray<FVector3d> Nrm;
		for (int32 I = 0; I <= Seg; ++I)
		{
			const FVector3d Tn = (C[FMath::Min(I + 1, Seg)] - C[FMath::Max(I - 1, 0)]).GetSafeNormal();
			FVector3d A = FVector3d::CrossProduct(Tn, FVector3d::ZAxisVector);
			if (A.SquaredLength() < 0.01) { A = FVector3d::CrossProduct(Tn, FVector3d::YAxisVector); }
			A.Normalize();
			const FVector3d B = FVector3d::CrossProduct(Tn, A);
			const double R = RadiusCm * (1.0 + 0.12 * FMath::Sin(I * 1.7 + Ph));   // peristaltic bulges
			for (int32 K = 0; K < Ring; ++K)
			{
				const double Th = 6.28318 * K / Ring;
				const FVector3d Dn = A * FMath::Cos(Th) + B * FMath::Sin(Th);
				Vtx.Add(M.AppendVertex(C[I] + Dn * R));
				Nrm.Add(Dn);
			}
		}
		for (int32 I = 0; I < Seg; ++I)
		{
			for (int32 K = 0; K < Ring; ++K)
			{
				const int32 K2 = (K + 1) % Ring;
				const int32 A = Vtx[I * Ring + K], B = Vtx[I * Ring + K2], Cc = Vtx[(I + 1) * Ring + K], D = Vtx[(I + 1) * Ring + K2];
				const int32 Tris[2][3] = { { A, Cc, B }, { B, Cc, D } };
				const int32 Idx[2][3] = { { I * Ring + K, (I + 1) * Ring + K, I * Ring + K2 }, { I * Ring + K2, (I + 1) * Ring + K, (I + 1) * Ring + K2 } };
				for (int32 Q = 0; Q < 2; ++Q)
				{
					const int32 T = M.AppendTriangle(Tris[Q][0], Tris[Q][1], Tris[Q][2]);
					if (T < 0) { continue; }
					FIndex3i Eu, En;
					for (int32 J = 0; J < 3; ++J)
					{
						const int32 Vi = Idx[Q][J];
						Eu[J] = Uv->AppendElement(FVector2f(float(Vi / Ring) / Seg * 6.f, float(Vi % Ring) / Ring));
						En[J] = Nr->AppendElement(FVector3f(Nrm[Vi]));
					}
					Uv->SetTriangle(T, Eu);
					Nr->SetTriangle(T, En);
					At->GetMaterialID()->SetValue(T, MatId);
				}
			}
		}
	}

	namespace
	{
		/** Sweeps a closed ring along Path. Radius(i, theta) in cm. UV: u = arc length / 4 cm, v = theta / 2pi. */
		void SweepTube(FDynamicMesh3& M, const TArray<FVector3d>& C, int32 Ring, TFunctionRef<double(int32, double)> Radius, int32 MatId)
		{
			M.Clear();
			M.EnableAttributes();
			FDynamicMeshAttributeSet* At = M.Attributes();
			At->SetNumUVLayers(1);
			At->EnableMaterialID();
			FDynamicMeshUVOverlay* Uv = At->GetUVLayer(0);
			FDynamicMeshNormalOverlay* Nr = At->PrimaryNormals();
			const int32 Seg = C.Num() - 1;
			if (Seg < 2) { return; }
			TArray<int32> Vtx;
			TArray<FVector3d> Nrm;
			TArray<double> Arc;
			double Acc = 0.0;
			Arc.Add(0.0);
			for (int32 I = 1; I <= Seg; ++I) { Acc += (C[I] - C[I - 1]).Length(); Arc.Add(Acc); }
			FVector3d A = FVector3d::CrossProduct((C[1] - C[0]).GetSafeNormal(), FVector3d::ZAxisVector);
			if (A.SquaredLength() < 0.01) { A = FVector3d::XAxisVector; }
			A.Normalize();
			for (int32 I = 0; I <= Seg; ++I)
			{
				const FVector3d Tn = (C[FMath::Min(I + 1, Seg)] - C[FMath::Max(I - 1, 0)]).GetSafeNormal();
				A = (A - Tn * A.Dot(Tn)).GetSafeNormal();   // parallel transport: no twisting of the frame
				const FVector3d B = FVector3d::CrossProduct(Tn, A);
				for (int32 K = 0; K < Ring; ++K)
				{
					const double Th = 6.283185307 * K / Ring;
					const FVector3d Dn = A * FMath::Cos(Th) + B * FMath::Sin(Th);
					Vtx.Add(M.AppendVertex(C[I] + Dn * Radius(I, Th)));
					Nrm.Add(Dn);
				}
			}
			for (int32 I = 0; I < Seg; ++I)
			{
				for (int32 K = 0; K < Ring; ++K)
				{
					const int32 K2 = (K + 1) % Ring;
					const int32 Ia[2][3] = { { I * Ring + K, (I + 1) * Ring + K, I * Ring + K2 }, { I * Ring + K2, (I + 1) * Ring + K, (I + 1) * Ring + K2 } };
					for (int32 Q = 0; Q < 2; ++Q)
					{
						const int32 T = M.AppendTriangle(Vtx[Ia[Q][0]], Vtx[Ia[Q][1]], Vtx[Ia[Q][2]]);
						if (T < 0) { continue; }
						FIndex3i Eu, En;
						for (int32 J = 0; J < 3; ++J)
						{
							const int32 Vi = Ia[Q][J];
							const double Th = double(Vi % Ring) / Ring;
							Eu[J] = Uv->AppendElement(FVector2f(float(Arc[Vi / Ring] / 4.0), float(Th + ((K == Ring - 1 && Vi % Ring == 0) ? 1.0 : 0.0))));
							En[J] = Nr->AppendElement(FVector3f(Nrm[Vi]));
						}
						Uv->SetTriangle(T, Eu);
						Nr->SetTriangle(T, En);
						At->GetMaterialID()->SetValue(T, MatId);
					}
				}
			}
		}
	}

	void BuildBowelMass(FDynamicMesh3& M, double LenCm, uint32 Seed, int32 MatId, bool bLarge)
	{
		FRandomStream Rs(static_cast<int32>(Seed) + 17);
		TArray<FVector3d> C;
		if (bLarge)
		{
			// a sigmoid-like C-shaped segment
			const int32 N = FMath::Clamp(int32(LenCm / 0.8), 20, 140);
			const double R = LenCm / 3.4;
			for (int32 I = 0; I <= N; ++I)
			{
				const double A = -1.7 + 3.4 * double(I) / N;
				C.Add(FVector3d(R * FMath::Sin(A), 0.25 * R * FMath::Sin(A * 2.0 + Seed), 0.5 * R * (1.0 - FMath::Cos(A))));
			}
			const int32 Ring = 14;
			SweepTube(M, C, Ring, [&](int32 I, double Th)
			{
				const double S = double(I) / C.Num() * LenCm;
				// haustra: pouches every ~4.5 cm pinched between, three teniae coli as longitudinal ridges
				const double Haus = 0.78 + 0.22 * FMath::Pow(FMath::Abs(FMath::Cos(PI * S / 4.5)), 0.55);
				return 3.0 * Haus * (1.0 - 0.07 * FMath::Cos(3.0 * Th));
			}, MatId);
			return;
		}
		// small bowel: smooth random walk with a minimum bend radius, kept inside a flat ellipsoid (the pile)
		const FVector3d Rad(13.0, 10.0, 4.5);
		FVector3d P(-Rad.X * 0.8, 0.0, 1.4), Dir(1.0, 0.2, 0.0);
		Dir.Normalize();
		FVector3d Turn(0.0, 0.0, 1.0);
		const double Step = 0.9;
		const int32 N = FMath::Clamp(int32(LenCm / Step), 30, 420);
		for (int32 I = 0; I <= N; ++I)
		{
			C.Add(P);
			Turn = (Turn + FVector3d(Rs.FRandRange(-0.25f, 0.25f), Rs.FRandRange(-0.25f, 0.25f), Rs.FRandRange(-0.25f, 0.25f))).GetSafeNormal();
			const FVector3d Out(P.X / Rad.X, P.Y / Rad.Y, (P.Z - 2.0) / Rad.Z);
			const double Dist = Out.Length();
			FVector3d Steer = FVector3d::CrossProduct(Dir, Turn).GetSafeNormal() * 0.20;   // <= 0.2 rad per cm step ~ bend radius 4.5 cm
			if (Dist > 0.8) { Steer += -Out * (Dist - 0.8) * 0.35; }
			Dir = (Dir + Steer).GetSafeNormal();
			P += Dir * Step;
			P.Z = FMath::Max(P.Z, 1.4);
		}
		SweepTube(M, C, 12, [&](int32 I, double Th) { return 1.4 * (1.0 + 0.10 * FMath::Sin(I * 0.9 + Seed) + 0.04 * FMath::Cos(3.0 * Th)); }, MatId);
	}

	void BuildGape(FDynamicMesh3& M, double LenCm, double WidthCm, double DepthCm, int32 MatId)
	{
		M.Clear();
		M.EnableAttributes();
		FDynamicMeshAttributeSet* At = M.Attributes();
		At->SetNumUVLayers(1);
		At->EnableMaterialID();
		FDynamicMeshUVOverlay* Uv = At->GetUVLayer(0);
		FDynamicMeshNormalOverlay* Nr = At->PrimaryNormals();
		const int32 NR = 9, NS = 28;
		const double a = LenCm * 0.5, b = WidthCm * 0.5;
		auto Z = [&](double R) { return -DepthCm * (1.0 - R * R) + 0.35 * FMath::Exp(-FMath::Square((R - 0.97) / 0.07)); };   // dish + raised lips
		TArray<int32> V;
		TArray<FVector3d> Nm;
		TArray<FVector2f> Tc;
		V.Add(M.AppendVertex(FVector3d(0, 0, Z(0.0))));
		Nm.Add(FVector3d(0, 0, 1));
		Tc.Add(FVector2f(0.5f, 0.5f));
		for (int32 R = 1; R <= NR; ++R)
		{
			const double r = double(R) / NR;
			for (int32 S = 0; S < NS; ++S)
			{
				const double Ph = 6.283185307 * S / NS;
				const double x = a * r * FMath::Cos(Ph), y = b * r * FMath::Sin(Ph);
				V.Add(M.AppendVertex(FVector3d(x, y, Z(r))));
				const double dz = (Z(r + 0.02) - Z(r - 0.02)) / 0.04;
				FVector3d N(-dz * FMath::Cos(Ph) / FMath::Max(a, 1.0), -dz * FMath::Sin(Ph) / FMath::Max(b, 0.5), 1.0);
				Nm.Add(N.GetSafeNormal());
				Tc.Add(FVector2f(float(0.5 + 0.5 * r * FMath::Cos(Ph)), float(0.5 + 0.5 * r * FMath::Sin(Ph))));
			}
		}
		auto Add = [&](int32 A, int32 B2, int32 C2)
		{
			const int32 T = M.AppendTriangle(V[A], V[B2], V[C2]);
			if (T < 0) { return; }
			const int32 I3[3] = { A, B2, C2 };
			FIndex3i Eu, En;
			for (int32 J = 0; J < 3; ++J) { Eu[J] = Uv->AppendElement(Tc[I3[J]]); En[J] = Nr->AppendElement(FVector3f(Nm[I3[J]])); }
			Uv->SetTriangle(T, Eu);
			Nr->SetTriangle(T, En);
			At->GetMaterialID()->SetValue(T, MatId);
		};
		for (int32 S = 0; S < NS; ++S) { Add(0, 1 + S, 1 + (S + 1) % NS); }
		for (int32 R = 1; R < NR; ++R)
		{
			for (int32 S = 0; S < NS; ++S)
			{
				const int32 A0 = 1 + (R - 1) * NS + S, A1 = 1 + (R - 1) * NS + (S + 1) % NS, B0 = 1 + R * NS + S, B1 = 1 + R * NS + (S + 1) % NS;
				Add(A0, B0, A1);
				Add(A1, B0, B1);
			}
		}
	}

	void MakeBowelTexture(TArray<FColor>& Out, int32 W, int32 H, uint32 Seed, bool bLarge)
	{
		Out.SetNum(W * H);
		const FColor Base = bLarge ? FColor(200, 160, 128, 255) : FColor(232, 170, 146, 255);
		const FColor Dark = bLarge ? FColor(170, 128, 100, 255) : FColor(206, 132, 112, 255);
		for (int32 Y = 0; Y < H; ++Y)
		{
			for (int32 X = 0; X < W; ++X)
			{
				const float N = Noise(X * 0.08f, Y * 0.08f, Seed) * 0.6f + Noise(X * 0.3f, Y * 0.3f, Seed + 3) * 0.4f;
				Out[Y * W + X] = Mix(Base, Dark, N);
			}
		}
		// fine serosal vessels: thin red branching lines
		FRandomStream Rs(static_cast<int32>(Seed) + 91);
		for (int32 L = 0; L < 26; ++L)
		{
			float X = Rs.FRandRange(0.f, float(W)), Y = Rs.FRandRange(0.f, float(H));
			float A = Rs.FRandRange(0.f, 6.28f);
			for (int32 S = 0; S < 70; ++S)
			{
				A += Rs.FRandRange(-0.35f, 0.35f);
				X += FMath::Cos(A) * 1.2f; Y += FMath::Sin(A) * 1.2f;
				const int32 Ix = (int32(X) % W + W) % W, Iy = (int32(Y) % H + H) % H;
				Out[Iy * W + Ix] = Mix(Out[Iy * W + Ix], FColor(170, 28, 36, 255), 0.85f);
				if (S % 17 == 16) { A += Rs.FRandRange(-1.0f, 1.0f); }
			}
		}
	}

	void MakeGapeTexture(TArray<FColor>& Out, TArray<FColor>& Nrm, int32 N, uint32 Seed, bool bBowelInside)
	{
		Out.SetNum(N * N);
		Nrm.Init(FColor(128, 128, 255, 255), N * N);
		for (int32 Y = 0; Y < N; ++Y)
		{
			for (int32 X = 0; X < N; ++X)
			{
				const float U = (X + 0.5f) / N * 2.f - 1.f, V = (Y + 0.5f) / N * 2.f - 1.f;
				const float R = FMath::Sqrt(U * U + V * V);
				const float Cx = U * 6.f, Cy = V * 6.f;
				FColor C;
				if (R > 1.f) { C = FColor(0, 0, 0, 0); }
				else if (R > 0.90f) { C = TissueColor(TEXT("skin"), NAME_None, Cx, Cy, Seed); }
				else if (R > 0.80f) { C = TissueColor(TEXT("fat"), NAME_None, Cx, Cy, Seed); }
				else if (R > 0.55f || !bBowelInside) { C = TissueColor(TEXT("muscle"), NAME_None, Cx, Cy, Seed); }
				else { C = TissueColor(TEXT("bowel"), NAME_None, Cx, Cy, Seed); }
				if (R <= 1.f && R > 0.6f) { C = Mix(C, FColor(104, 14, 16, 255), FMath::Clamp((R - 0.6f) * 0.9f, 0.f, 0.6f)); }   // blood pooled toward the lips
				Out[Y * N + X] = C;
			}
		}
	}
}
