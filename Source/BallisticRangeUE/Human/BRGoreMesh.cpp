// WAVE 4 GORE: pure geometry (see BRGoreMesh.h). Worker-thread safe.
#include "Human/BRGoreMesh.h"

#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "MeshQueries.h"
#include "Destruction/BRMeshOps.h"
#include "Async/ParallelFor.h"

namespace BRGore
{
	using namespace UE::Geometry;

	namespace
	{
		/** Fragment layout used by the destruction pipeline (BOOM's FBuilder::ToDynamicMesh does the same). */
		void InitLayout(FDynamicMesh3& M)
		{
			M.Clear();
			M.EnableAttributes();
			FDynamicMeshAttributeSet* A = M.Attributes();
			A->SetNumUVLayers(3);
			A->EnablePrimaryColors();
			A->EnableMaterialID();
		}

		struct FWeldGrid
		{
			double H = 0.02;
			TMap<FIntVector, TArray<int32, TInlineAllocator<2>>> Cells;
			FIntVector Key(const FVector3d& P) const
			{
				return FIntVector(FMath::FloorToInt32(P.X / H), FMath::FloorToInt32(P.Y / H), FMath::FloorToInt32(P.Z / H));
			}
			int32 Find(const FDynamicMesh3& M, const FVector3d& P) const
			{
				const FIntVector K = Key(P);
				const double H2 = H * H;
				for (int32 X = -1; X <= 1; ++X)
				for (int32 Y = -1; Y <= 1; ++Y)
				for (int32 Z = -1; Z <= 1; ++Z)
				{
					if (const TArray<int32, TInlineAllocator<2>>* C = Cells.Find(K + FIntVector(X, Y, Z)))
					{
						for (const int32 V : *C)
						{
							if (FVector3d::DistSquared(M.GetVertex(V), P) <= H2)
							{
								return V;
							}
						}
					}
				}
				return INDEX_NONE;
			}
			void Add(const FVector3d& P, int32 V) { Cells.FindOrAdd(Key(P)).Add(V); }
		};

		/** Deterministic hash noise in [0, 1). */
		double Hash01(int32 X, int32 Y, int32 Z, uint32 Seed)
		{
			uint32 H = static_cast<uint32>(X) * 73856093u ^ static_cast<uint32>(Y) * 19349663u ^ static_cast<uint32>(Z) * 83492791u ^ (Seed * 2654435761u);
			H ^= H >> 13;
			H *= 0x5bd1e995u;
			H ^= H >> 15;
			return static_cast<double>(H & 0xFFFFFF) / static_cast<double>(0x1000000);
		}

		/** Smooth value noise in [-1, 1] (trilinear over Hash01 lattice). */
		double ValueNoise(const FVector3d& P, uint32 Seed)
		{
			const FVector3d F(FMath::Floor(P.X), FMath::Floor(P.Y), FMath::Floor(P.Z));
			const FVector3d T = P - F;
			const FVector3d S(T.X * T.X * (3 - 2 * T.X), T.Y * T.Y * (3 - 2 * T.Y), T.Z * T.Z * (3 - 2 * T.Z));
			const int32 X = static_cast<int32>(F.X), Y = static_cast<int32>(F.Y), Z = static_cast<int32>(F.Z);
			double C[8];
			for (int32 I = 0; I < 8; ++I)
			{
				C[I] = Hash01(X + (I & 1), Y + ((I >> 1) & 1), Z + ((I >> 2) & 1), Seed);
			}
			const double X00 = FMath::Lerp(C[0], C[1], S.X), X10 = FMath::Lerp(C[2], C[3], S.X);
			const double X01 = FMath::Lerp(C[4], C[5], S.X), X11 = FMath::Lerp(C[6], C[7], S.X);
			return 2.0 * FMath::Lerp(FMath::Lerp(X00, X10, S.Y), FMath::Lerp(X01, X11, S.Y), S.Z) - 1.0;
		}

		/** Appends one triangle with per-corner attribute elements (no sharing: crisp material / colour boundaries). */
		int32 AddTri(FDynamicMesh3& M, int32 A, int32 B, int32 C, int32 Mat, const FVector3f N[3], const FVector2f Uv0[3], const FVector2f Uv1[3],
		             const FVector2f& Uv2, const FVector4f Col[3])
		{
			const int32 T = M.AppendTriangle(A, B, C);
			if (T < 0)
			{
				return T;
			}
			FDynamicMeshAttributeSet* At = M.Attributes();
			FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
			FDynamicMeshUVOverlay* U0 = At->GetUVLayer(0);
			FDynamicMeshUVOverlay* U1 = At->GetUVLayer(1);
			FDynamicMeshUVOverlay* U2 = At->GetUVLayer(2);
			FDynamicMeshColorOverlay* Co = At->PrimaryColors();
			FIndex3i En, E0, E1, E2, Ec;
			for (int32 K = 0; K < 3; ++K)
			{
				En[K] = No->AppendElement(N[K]);
				E0[K] = U0->AppendElement(Uv0[K]);
				E1[K] = U1->AppendElement(Uv1[K]);
				E2[K] = U2->AppendElement(Uv2);
				Ec[K] = Co->AppendElement(Col[K]);
			}
			No->SetTriangle(T, En);
			U0->SetTriangle(T, E0);
			U1->SetTriangle(T, E1);
			U2->SetTriangle(T, E2);
			Co->SetTriangle(T, Ec);
			At->GetMaterialID()->SetValue(T, Mat);
			return T;
		}

		FVector3f FlatNormal(const FDynamicMesh3& M, int32 A, int32 B, int32 C)
		{
			const FVector3d Pa = M.GetVertex(A), Pb = M.GetVertex(B), Pc = M.GetVertex(C);
			// FDynamicMesh3::GetTriNormal convention (UE handedness): (C - A) x (B - A)
			const FVector3d N = (Pc - Pa).Cross(Pb - Pa);
			const double L = N.Length();
			return L > 1e-12 ? FVector3f(N / L) : FVector3f(0, 0, 1);
		}
	}

	FVector2d VolumeArea(const FDynamicMesh3& M)
	{
		return TMeshQueries<FDynamicMesh3>::GetVolumeArea(M);
	}

	// ─── posed build ────────────────────────────────────────────────────────────────────────────────────────────────
	bool BuildPosedMesh(const TArray<FPoseInput>& In, FDynamicMesh3& Out, const FPosedMeshOpts& O, FPosedStats* Stats)
	{
		InitLayout(Out);
		FPosedStats St;
		FDynamicMeshAttributeSet* At = Out.Attributes();
		FDynamicMeshNormalOverlay* No = At->PrimaryNormals();
		FDynamicMeshUVOverlay* U0 = At->GetUVLayer(0);
		FDynamicMeshUVOverlay* U1 = At->GetUVLayer(1);
		FDynamicMeshUVOverlay* U2 = At->GetUVLayer(2);
		FDynamicMeshColorOverlay* Co = At->PrimaryColors();
		FDynamicMeshMaterialAttribute* Mt = At->GetMaterialID();
		FWeldGrid Grid;
		Grid.H = FMath::Max(1e-4, O.WeldCm);
		for (const FPoseInput& P : In)
		{
			if (!P.Src.IsValid())
			{
				continue;
			}
			const FSkinSource& S = *P.Src;
			const int32 NV = S.Pos.Num();
			if (NV == 0 || S.Bones.Num() != NV || S.Weights.Num() != NV || P.Skin.Num() != S.BoneNames.Num())
			{
				continue;
			}
			// which vertices are used by kept triangles
			TArray<uint8> Used;
			Used.SetNumZeroed(NV);
			for (int32 T = 0; T < S.NumTris(); ++T)
			{
				const int32 Slot = S.TriSlot[T];
				if (!P.SlotMap.IsValidIndex(Slot) || P.SlotMap[Slot] < 0)
				{
					continue;
				}
				for (int32 K = 0; K < 3; ++K)
				{
					const int32 V = S.Tris[T * 3 + K];
					if (V >= 0 && V < NV)
					{
						Used[V] = 1;
					}
				}
			}
			TArray<int32> Vid, En, E0, E1, E2, Ec;
			Vid.Init(INDEX_NONE, NV);
			En.Init(INDEX_NONE, NV);
			E0.Init(INDEX_NONE, NV);
			E1.Init(INDEX_NONE, NV);
			E2.Init(INDEX_NONE, NV);
			Ec.Init(INDEX_NONE, NV);
			TArray<FVector3d> PosedP;
			TArray<FVector3f> PosedN;
			PosedP.SetNumUninitialized(NV);
			PosedN.SetNumUninitialized(NV);
			for (int32 V = 0; V < NV; ++V)
			{
				if (!Used[V])
				{
					continue;
				}
				const FIntVector4& B = S.Bones[V];
				const FVector4f& W = S.Weights[V];
				FVector3f Pp(0.f), Pn(0.f);
				for (int32 K = 0; K < 4; ++K)
				{
					const float Wk = W[K];
					const int32 Bk = B[K];
					if (Wk <= 0.f || !P.Skin.IsValidIndex(Bk))
					{
						continue;
					}
					const FMatrix44f& M = P.Skin[Bk];
					Pp += M.TransformPosition(S.Pos[V]) * Wk;
					Pn += M.TransformVector(S.Nrm[V]) * Wk;
				}
				PosedP[V] = FVector3d(Pp);
				PosedN[V] = Pn.GetSafeNormal(1e-8f, FVector3f(0, 0, 1));
				int32 Mv = O.bWeld ? Grid.Find(Out, PosedP[V]) : INDEX_NONE;
				if (Mv == INDEX_NONE)
				{
					Mv = Out.AppendVertex(PosedP[V]);
					if (O.bWeld)
					{
						Grid.Add(PosedP[V], Mv);
					}
				}
				else
				{
					++St.Welded;
				}
				Vid[V] = Mv;
			}
			auto Elements = [&](int32 V, int32& Ean, int32& Ea0, int32& Ea1, int32& Ea2, int32& Eac)
			{
				Ean = No->AppendElement(PosedN[V]);
				Ea0 = U0->AppendElement(S.UV0.IsValidIndex(V) ? S.UV0[V] : FVector2f::ZeroVector);
				Ea1 = U1->AppendElement(S.UV1.IsValidIndex(V) ? S.UV1[V] : FVector2f::ZeroVector);
				Ea2 = U2->AppendElement(O.UV2);
				Eac = Co->AppendElement(O.Color);
			};
			for (int32 T = 0; T < S.NumTris(); ++T)
			{
				const int32 Slot = S.TriSlot[T];
				if (!P.SlotMap.IsValidIndex(Slot) || P.SlotMap[Slot] < 0)
				{
					continue;
				}
				const int32 Sv[3] = { S.Tris[T * 3], S.Tris[T * 3 + 1], S.Tris[T * 3 + 2] };
				if (Sv[0] < 0 || Sv[1] < 0 || Sv[2] < 0 || Sv[0] >= NV || Sv[1] >= NV || Sv[2] >= NV)
				{
					++St.Dropped;
					continue;
				}
				int32 A = Vid[Sv[0]], B = Vid[Sv[1]], C = Vid[Sv[2]];
				if (A == B || B == C || A == C)
				{
					++St.Dropped;   // collapsed by the weld (sliver)
					continue;
				}
				int32 Tid = Out.AppendTriangle(A, B, C);
				bool bOwnElems = false;
				if (Tid == FDynamicMesh3::NonManifoldID)
				{
					// fin / overlapping layer after the weld: keep the triangle on its own vertices
					A = Out.AppendVertex(PosedP[Sv[0]]);
					B = Out.AppendVertex(PosedP[Sv[1]]);
					C = Out.AppendVertex(PosedP[Sv[2]]);
					Tid = Out.AppendTriangle(A, B, C);
					bOwnElems = true;
					++St.NonManifold;
				}
				if (Tid < 0)
				{
					++St.Dropped;
					continue;
				}
				FIndex3i Tn, T0, T1, T2, Tc;
				for (int32 K = 0; K < 3; ++K)
				{
					const int32 V = Sv[K];
					if (bOwnElems)
					{
						Elements(V, Tn[K], T0[K], T1[K], T2[K], Tc[K]);
						continue;
					}
					if (En[V] == INDEX_NONE)
					{
						Elements(V, En[V], E0[V], E1[V], E2[V], Ec[V]);
					}
					Tn[K] = En[V];
					T0[K] = E0[V];
					T1[K] = E1[V];
					T2[K] = E2[V];
					Tc[K] = Ec[V];
				}
				No->SetTriangle(Tid, Tn);
				U0->SetTriangle(Tid, T0);
				U1->SetTriangle(Tid, T1);
				U2->SetTriangle(Tid, T2);
				Co->SetTriangle(Tid, Tc);
				Mt->SetValue(Tid, P.SlotMap[Slot]);
			}
		}
		St.Verts = Out.VertexCount();
		St.Tris = Out.TriangleCount();
		if (St.Tris > 0)
		{
			// winding vs the asset's own (outward) vertex normals: robust with open clothing layers, where a signed
			// volume depends on the origin. If the skinned sources are wound the other way round than FDynamicMesh3's
			// convention, flip the triangles only (the normals are right).
			double Agree = 0.0;
			for (const int32 T : Out.TriangleIndicesItr())
			{
				if (!No->IsSetTriangle(T))
				{
					continue;
				}
				FVector3d Gn, Gc;
				double Ga;
				Out.GetTriInfo(T, Gn, Ga, Gc);
				const FIndex3i E = No->GetTriangle(T);
				const FVector3f Vn = No->GetElement(E.A) + No->GetElement(E.B) + No->GetElement(E.C);
				Agree += Ga * FMath::Sign(Gn.Dot(FVector3d(Vn)));
			}
			if (Agree < 0.0)
			{
				Out.ReverseOrientation(false);
				St.bFlipped = true;
			}
			const FVector2d VA = VolumeArea(Out);
			St.SignedVolumeCm3 = VA.X;
			St.AreaCm2 = VA.Y;
		}
		if (Stats)
		{
			*Stats = St;
		}
		return St.Tris > 0;
	}

	// ─── cranial destruction ─────────────────────────────────────────────────────────────────────────────────────────
	namespace
	{
		struct FTriInfo
		{
			FVector3d C = FVector3d::Zero(), N = FVector3d::ZAxisVector;
			double A = 0.0;
		};

		void BuildPlate(const FDynamicMesh3& Src, const TArray<int32>& Tris, const TArray<int32>& Label, int32 L, const TArray<FTriInfo>& Ti, double OutSign,
		                const FHeadParams& P, FHeadPiece& Piece)
		{
			FDynamicMesh3& M = Piece.Mesh;
			InitLayout(M);
			const FDynamicMeshAttributeSet* SA = Src.Attributes();
			const FDynamicMeshNormalOverlay* SN = SA ? SA->PrimaryNormals() : nullptr;
			const FDynamicMeshUVOverlay* S0 = SA && SA->NumUVLayers() > 0 ? SA->GetUVLayer(0) : nullptr;
			const FDynamicMeshUVOverlay* S1 = SA && SA->NumUVLayers() > 1 ? SA->GetUVLayer(1) : nullptr;
			const double Thick = FMath::Max(0.2, P.ScalpCm + P.BoneCm);
			// rows of the fracture wall (fraction of the thickness): outer skin | scalp / bone boundary | diploe | inner table
			const double Rows[4] = { 0.0, P.ScalpCm / Thick, (P.ScalpCm + 0.5 * P.BoneCm) / Thick, 1.0 };
			TMap<int32, int32> Outer;   // src vid -> outer vid
			TMap<int32, FVector3d> VN;  // src vid -> outward normal (area weighted, this plate's triangles only)
			for (const int32 T : Tris)
			{
				const FIndex3i V = Src.GetTriangle(T);
				for (int32 K = 0; K < 3; ++K)
				{
					if (!Outer.Contains(V[K]))
					{
						Outer.Add(V[K], M.AppendVertex(Src.GetVertex(V[K])));
					}
					VN.FindOrAdd(V[K], FVector3d::Zero()) += Ti[T].N * (Ti[T].A * OutSign);
				}
			}
			// inner surface: offset inward along the outward normal, smoothed over the plate's own edges
			TMap<int32, FVector3d> InnerP;
			for (const TPair<int32, int32>& It : Outer)
			{
				const FVector3d N = VN[It.Key].GetSafeNormal();
				InnerP.Add(It.Key, Src.GetVertex(It.Key) - N * Thick);
			}
			TMap<int32, TArray<int32, TInlineAllocator<8>>> Nbr;
			for (const int32 T : Tris)
			{
				const FIndex3i V = Src.GetTriangle(T);
				for (int32 K = 0; K < 3; ++K)
				{
					Nbr.FindOrAdd(V[K]).AddUnique(V[(K + 1) % 3]);
					Nbr.FindOrAdd(V[K]).AddUnique(V[(K + 2) % 3]);
				}
			}
			for (int32 It = 0; It < P.SmoothIters; ++It)
			{
				TMap<int32, FVector3d> Next = InnerP;
				for (TPair<int32, FVector3d>& Q : Next)
				{
					const TArray<int32, TInlineAllocator<8>>& Nb = Nbr[Q.Key];
					if (Nb.Num() == 0)
					{
						continue;
					}
					FVector3d Avg = FVector3d::Zero();
					for (const int32 X : Nb)
					{
						Avg += InnerP[X];
					}
					Q.Value = 0.5 * InnerP[Q.Key] + 0.5 * (Avg / Nb.Num());
				}
				InnerP = MoveTemp(Next);
			}
			TMap<int32, int32> Inner;
			for (const TPair<int32, FVector3d>& Q : InnerP)
			{
				Inner.Add(Q.Key, M.AppendVertex(Q.Value));
			}
			const FVector4f Black(0.f, 0.f, 0.f, 1.f);
			const FVector4f Cols0[3] = { Black, Black, Black };
			// outer skin (source attributes)
			for (const int32 T : Tris)
			{
				const FIndex3i V = Src.GetTriangle(T);
				FVector3f N[3];
				FVector2f A0[3], A1[3];
				for (int32 K = 0; K < 3; ++K)
				{
					N[K] = FVector3f(VN[V[K]].GetSafeNormal());
					A0[K] = FVector2f::ZeroVector;
					A1[K] = FVector2f::ZeroVector;
				}
				if (SN && SN->IsSetTriangle(T))
				{
					const FIndex3i E = SN->GetTriangle(T);
					for (int32 K = 0; K < 3; ++K) { N[K] = SN->GetElement(E[K]); }
				}
				if (S0 && S0->IsSetTriangle(T))
				{
					const FIndex3i E = S0->GetTriangle(T);
					for (int32 K = 0; K < 3; ++K) { A0[K] = S0->GetElement(E[K]); }
				}
				if (S1 && S1->IsSetTriangle(T))
				{
					const FIndex3i E = S1->GetTriangle(T);
					for (int32 K = 0; K < 3; ++K) { A1[K] = S1->GetElement(E[K]); }
				}
				AddTri(M, Outer[V.A], Outer[V.B], Outer[V.C], P.MatSkin, N, A0, A1, FVector2f(1.f, 0.f), Cols0);
			}
			// inner table (reversed winding)
			for (const int32 T : Tris)
			{
				const FIndex3i V = Src.GetTriangle(T);
				const int32 A = Inner[V.A], B = Inner[V.C], C = Inner[V.B];
				const FVector3f Fn = FlatNormal(M, A, B, C);
				const FVector3f N[3] = { Fn, Fn, Fn };
				FVector2f Uv[3];
				for (int32 K = 0; K < 3; ++K)
				{
					const FVector3d Q = M.GetVertex(K == 0 ? A : (K == 1 ? B : C));
					Uv[K] = FVector2f(float(Q.X / 10.0), float(Q.Y / 10.0));
				}
				AddTri(M, A, B, C, P.MatBone, N, Uv, Uv, FVector2f(0.6f, 0.8f), Cols0);
			}
			// fracture walls along the plate's boundary edges
			TMap<int32, int32> Row1, Row2;
			auto RowV = [&](int32 SrcV, int32 R) -> int32
			{
				if (R == 0) return Outer[SrcV];
				if (R == 3) return Inner[SrcV];
				TMap<int32, int32>& Map = R == 1 ? Row1 : Row2;
				if (const int32* F = Map.Find(SrcV)) return *F;
				const FVector3d Po = Src.GetVertex(SrcV), Pi = InnerP[SrcV];
				const int32 Nv = M.AppendVertex(FMath::Lerp(Po, Pi, Rows[R]));
				Map.Add(SrcV, Nv);
				return Nv;
			};
			const float MaxD = static_cast<float>(FMath::Max(0.5, P.FleshMaxDepthCm));
			for (const int32 T : Tris)
			{
				const FIndex3i V = Src.GetTriangle(T);
				const FIndex3i Nt = Src.GetTriNeighbourTris(T);
				for (int32 K = 0; K < 3; ++K)
				{
					const int32 Nb = Nt[K];
					if (Nb != FDynamicMesh3::InvalidID && Label.IsValidIndex(Nb) && Label[Nb] == L)
					{
						continue;   // interior edge of the plate
					}
					// triangle edge K runs V[K] -> V[K+1] (FDynamicMesh3: edge k of a triangle is (v_k, v_k+1))
					const int32 Va = V[K], Vb = V[(K + 1) % 3];
					for (int32 R = 0; R < 3; ++R)
					{
						const int32 Ar = RowV(Va, R), Br = RowV(Vb, R), An = RowV(Va, R + 1), Bn = RowV(Vb, R + 1);
						const int32 Mat = R == 0 ? P.MatScalp : P.MatBone;
						// colours: scalp band R = depth / MaxDepth (skin -> fat), bone band G = marrow (0 tables, 1 diploe)
						auto Col = [&](int32 Row) -> FVector4f
						{
							if (R == 0)
							{
								return FVector4f(float(Rows[Row] * Thick) / MaxD, 0.f, 0.f, 1.f);
							}
							return FVector4f(0.f, Row == 2 ? 1.f : 0.f, 0.f, 1.f);
						};
						{
							const FVector3f Fn = FlatNormal(M, Br, Ar, An);
							const FVector3f N[3] = { Fn, Fn, Fn };
							const FVector2f Uv[3] = { FVector2f(0, float(Rows[R])), FVector2f(1, float(Rows[R])), FVector2f(1, float(Rows[R + 1])) };
							const FVector4f C[3] = { Col(R), Col(R), Col(R + 1) };
							AddTri(M, Br, Ar, An, Mat, N, Uv, Uv, FVector2f(0.6f, 0.8f), C);
						}
						{
							const FVector3f Fn = FlatNormal(M, Br, An, Bn);
							const FVector3f N[3] = { Fn, Fn, Fn };
							const FVector2f Uv[3] = { FVector2f(0, float(Rows[R])), FVector2f(1, float(Rows[R + 1])), FVector2f(0, float(Rows[R + 1])) };
							const FVector4f C[3] = { Col(R), Col(R + 1), Col(R + 1) };
							AddTri(M, Br, An, Bn, Mat, N, Uv, Uv, FVector2f(0.6f, 0.8f), C);
						}
					}
				}
			}
			FVector2d VA = VolumeArea(M);
			if (VA.X < 0.0)
			{
				// wound the other way round: flip the triangles, keep the skin's (outward) normals and recompute the flat
				// normals of the walls / inner table from the final winding
				M.ReverseOrientation(false);
				VA.X = -VA.X;
				FDynamicMeshNormalOverlay* No = M.Attributes()->PrimaryNormals();
				const FDynamicMeshMaterialAttribute* Mt = M.Attributes()->GetMaterialID();
				for (const int32 T : M.TriangleIndicesItr())
				{
					if (Mt->GetValue(T) == P.MatSkin || !No->IsSetTriangle(T))
					{
						continue;
					}
					const FIndex3i V = M.GetTriangle(T);
					const FVector3f Fn = FlatNormal(M, V.A, V.B, V.C);
					const FIndex3i E = No->GetTriangle(T);
					No->SetElement(E.A, Fn);
					No->SetElement(E.B, Fn);
					No->SetElement(E.C, Fn);
				}
			}
			double OuterA = 0.0;
			FVector3d Ctr = FVector3d::Zero();
			for (const int32 T : Tris)
			{
				OuterA += Ti[T].A;
				Ctr += Ti[T].C * Ti[T].A;
			}
			Piece.Centre = OuterA > 0.0 ? Ctr / OuterA : M.GetBounds().Center();
			Piece.AreaCm2 = OuterA;
			Piece.VolCm3 = VA.X > 0.0 ? VA.X : OuterA * Thick;
			Piece.MassKg = OuterA * (P.ScalpCm * P.ScalpDensity + P.BoneCm * P.BoneDensity) * 1e-6;
			Piece.bBrain = false;
		}

		/** A convoluted soft blob (brain matter): lat-long sphere with gyri-like ridges and a low-frequency lobe shape. */
		void BuildBrainBlob(const FVector3d& C, double R, double Squash, uint32 Seed, int32 Mat, FHeadPiece& Piece)
		{
			FDynamicMesh3& M = Piece.Mesh;
			InitLayout(M);
			const int32 NPhi = 15, NTh = 26;
			TArray<int32> Grid;
			Grid.Init(INDEX_NONE, NPhi * NTh);
			const FVector3d Off(Hash01(1, 2, 3, Seed) * 10.0, Hash01(4, 5, 6, Seed) * 10.0, Hash01(7, 8, 9, Seed) * 10.0);
			auto Shape = [&](const FVector3d& D) -> FVector3d
			{
				// torn lobe (low frequency, +-18 %) and convolutions: ridged noise = rounded gyri separated by narrow sulci
				// (adult gyri ~0.5-1 cm wide: ~3-4 folds across a 3-4 cm piece), depth ~9 % of the radius
				const double Lobe = 0.18 * ValueNoise(D * 1.3 + Off, Seed);
				const FVector3d Q = D * (R * 0.55) + Off;   // ~0.55 cycles per cm
				const double R1 = 1.0 - FMath::Abs(ValueNoise(Q, Seed + 3u));
				const double R2 = 1.0 - FMath::Abs(ValueNoise(Q * 2.1, Seed + 5u));
				const double Gy = 0.09 * (FMath::Pow(R1, 3.0) * 0.75 + FMath::Pow(R2, 3.0) * 0.25) - 0.045;
				const double Rr = R * (1.0 + Lobe + Gy);
				return C + FVector3d(D.X * Rr, D.Y * Rr, D.Z * Rr * Squash);
			};
			const int32 Top = M.AppendVertex(Shape(FVector3d(0, 0, 1)));
			const int32 Bot = M.AppendVertex(Shape(FVector3d(0, 0, -1)));
			for (int32 I = 1; I < NPhi - 1; ++I)
			{
				const double Phi = UE_DOUBLE_PI * I / (NPhi - 1);
				for (int32 J = 0; J < NTh; ++J)
				{
					const double Th = 2.0 * UE_DOUBLE_PI * J / NTh;
					const FVector3d D(FMath::Sin(Phi) * FMath::Cos(Th), FMath::Sin(Phi) * FMath::Sin(Th), FMath::Cos(Phi));
					Grid[I * NTh + J] = M.AppendVertex(Shape(D));
				}
			}
			TArray<FIndex3i> Faces;
			for (int32 J = 0; J < NTh; ++J)
			{
				const int32 J1 = (J + 1) % NTh;
				Faces.Add(FIndex3i(Top, Grid[1 * NTh + J1], Grid[1 * NTh + J]));
				Faces.Add(FIndex3i(Bot, Grid[(NPhi - 2) * NTh + J], Grid[(NPhi - 2) * NTh + J1]));
				for (int32 I = 1; I < NPhi - 2; ++I)
				{
					const int32 A = Grid[I * NTh + J], B = Grid[I * NTh + J1], Cc = Grid[(I + 1) * NTh + J], Dd = Grid[(I + 1) * NTh + J1];
					Faces.Add(FIndex3i(A, B, Dd));
					Faces.Add(FIndex3i(A, Dd, Cc));
				}
			}
			// smooth vertex normals (sum of face normals)
			TArray<FVector3d> VNrm;
			VNrm.Init(FVector3d::Zero(), M.MaxVertexID());
			for (const FIndex3i& F : Faces)
			{
				const FVector3f N = FlatNormal(M, F.A, F.B, F.C);
				const double Ar = (M.GetVertex(F.B) - M.GetVertex(F.A)).Cross(M.GetVertex(F.C) - M.GetVertex(F.A)).Length();
				for (int32 K = 0; K < 3; ++K) { VNrm[F[K]] += FVector3d(N) * Ar; }
			}
			const FVector4f Black(0.f, 0.f, 0.f, 1.f);
			const FVector4f Cols[3] = { Black, Black, Black };
			for (const FIndex3i& F : Faces)
			{
				FVector3f N[3];
				FVector2f Uv[3];
				for (int32 K = 0; K < 3; ++K)
				{
					N[K] = FVector3f(VNrm[F[K]].GetSafeNormal());
					const FVector3d Q = (M.GetVertex(F[K]) - C) / FMath::Max(R, 0.1);
					Uv[K] = FVector2f(float(0.5 + 0.5 * Q.X), float(0.5 + 0.5 * Q.Y));
				}
				AddTri(M, F.A, F.B, F.C, Mat, N, Uv, Uv, FVector2f(0.6f, 0.9f), Cols);
			}
			FVector2d VA = VolumeArea(M);
			if (VA.X < 0.0)
			{
				M.ReverseOrientation(true);
				VA.X = -VA.X;
			}
			Piece.Centre = C;
			Piece.VolCm3 = VA.X;
			Piece.AreaCm2 = VA.Y;
			Piece.bBrain = true;
		}
	}

	bool BuildHeadPieces(const FDynamicMesh3& HeadSkin, const FHeadParams& P, TArray<FHeadPiece>& Out, FHeadStats* Stats, const FDynamicMesh3* Hair)
	{
		Out.Reset();
		// NO reallocation while the pieces are built: TArray relocates its elements bitwise, which leaves each
		// FDynamicMesh3's attribute set pointing at the old address (FDynamicMeshAttributeSet::ParentMesh) - the next
		// overlay edit on a relocated plate reads freed memory (crash found in the hair pass)
		Out.Reserve(FMath::Clamp(P.Plates, 2, 64) + 18);
		FHeadStats St;
		const int32 MaxT = HeadSkin.MaxTriangleID();
		if (HeadSkin.TriangleCount() < 16)
		{
			return false;
		}
		TArray<FTriInfo> Ti;
		Ti.SetNum(MaxT);
		TArray<int32> All;
		double TotA = 0.0;
		FVector3d Ctr = FVector3d::Zero();
		for (const int32 T : HeadSkin.TriangleIndicesItr())
		{
			FVector3d N, C;
			double A;
			HeadSkin.GetTriInfo(T, N, A, C);
			Ti[T].N = N;
			Ti[T].A = A;
			Ti[T].C = C;
			All.Add(T);
			TotA += A;
			Ctr += C * A;
		}
		if (TotA <= 0.0)
		{
			return false;
		}
		Ctr /= TotA;
		// orientation: +1 if the triangle normals point away from the head centre
		double Side = 0.0;
		for (const int32 T : All)
		{
			Side += Ti[T].A * Ti[T].N.Dot(Ti[T].C - Ctr);
		}
		const double OutSign = Side >= 0.0 ? 1.0 : -1.0;
		St.CraniumCentre = Ctr;

		// ── seeds: a share near the exit (finer there), the rest by farthest-point sampling ──
		FRandomStream Rng(static_cast<int32>(P.Seed));
		const int32 K = FMath::Clamp(P.Plates, 2, 64);
		TArray<FVector3d> Seeds;
		TArray<double> SeedW;
		{
			const int32 NExit = FMath::Clamp(FMath::RoundToInt32(P.ExitShare * K), 0, K - 1);
			TArray<int32> Near;
			for (const int32 T : All)
			{
				if (FVector3d::Dist(Ti[T].C, P.Exit) < P.ExitRadiusCm)
				{
					Near.Add(T);
				}
			}
			for (int32 I = 0; I < NExit && Near.Num() > 0; ++I)
			{
				Seeds.Add(Ti[Near[Rng.RandHelper(Near.Num())]].C);
			}
			TArray<double> MinD;
			MinD.Init(1e18, MaxT);
			auto Update = [&](const FVector3d& S)
			{
				for (const int32 T : All)
				{
					MinD[T] = FMath::Min(MinD[T], FVector3d::DistSquared(Ti[T].C, S));
				}
			};
			for (const FVector3d& S : Seeds)
			{
				Update(S);
			}
			if (Seeds.Num() == 0)
			{
				Seeds.Add(Ti[All[Rng.RandHelper(All.Num())]].C);
				Update(Seeds[0]);
			}
			while (Seeds.Num() < K)
			{
				int32 Best = All[0];
				double BestD = -1.0;
				for (const int32 T : All)
				{
					const double D = MinD[T] * (0.85 + 0.3 * Rng.FRand());
					if (D > BestD)
					{
						BestD = D;
						Best = T;
					}
				}
				Seeds.Add(Ti[Best].C);
				Update(Ti[Best].C);
			}
			for (int32 I = 0; I < Seeds.Num(); ++I)
			{
				SeedW.Add(1.0 + P.SizeJitter * (2.0 * Rng.FRand() - 1.0));
			}
		}

		// ── weighted Voronoi labels with a jagged (noisy) boundary ──
		TArray<int32> Label;
		Label.Init(INDEX_NONE, MaxT);
		for (const int32 T : All)
		{
			const double Jag = 0.6 * ValueNoise(Ti[T].C * 0.7, P.Seed + 11u);
			double BestD = 1e18;
			int32 Best = 0;
			for (int32 S = 0; S < Seeds.Num(); ++S)
			{
				const double D = FVector3d::Dist(Ti[T].C, Seeds[S]) / SeedW[S] + Jag;
				if (D < BestD)
				{
					BestD = D;
					Best = S;
				}
			}
			Label[T] = Best;
		}
		// ── clean-up: every label one connected patch; tiny patches merge into their neighbour ──
		for (int32 Pass = 0; Pass < 3; ++Pass)
		{
			TArray<int32> Comp;
			Comp.Init(INDEX_NONE, MaxT);
			TArray<TArray<int32>> Comps;
			TArray<double> CompA;
			for (const int32 T0 : All)
			{
				if (Comp[T0] != INDEX_NONE)
				{
					continue;
				}
				const int32 Ci = Comps.AddDefaulted();
				CompA.Add(0.0);
				TArray<int32> Stack = { T0 };
				Comp[T0] = Ci;
				while (Stack.Num())
				{
					const int32 T = Stack.Pop(EAllowShrinking::No);
					Comps[Ci].Add(T);
					CompA[Ci] += Ti[T].A;
					const FIndex3i Nb = HeadSkin.GetTriNeighbourTris(T);
					for (int32 J = 0; J < 3; ++J)
					{
						const int32 X = Nb[J];
						if (X != FDynamicMesh3::InvalidID && Comp[X] == INDEX_NONE && Label[X] == Label[T])
						{
							Comp[X] = Ci;
							Stack.Add(X);
						}
					}
				}
			}
			// biggest component per label keeps it
			TMap<int32, int32> BestComp;
			for (int32 Ci = 0; Ci < Comps.Num(); ++Ci)
			{
				const int32 L = Label[Comps[Ci][0]];
				const int32* B = BestComp.Find(L);
				if (!B || CompA[*B] < CompA[Ci])
				{
					BestComp.Add(L, Ci);
				}
			}
			bool bChanged = false;
			for (int32 Ci = 0; Ci < Comps.Num(); ++Ci)
			{
				const int32 L = Label[Comps[Ci][0]];
				if (BestComp[L] == Ci && CompA[Ci] >= P.MinPlateCm2)
				{
					continue;
				}
				// most common neighbouring label (by shared edges)
				TMap<int32, int32> Votes;
				for (const int32 T : Comps[Ci])
				{
					const FIndex3i Nb = HeadSkin.GetTriNeighbourTris(T);
					for (int32 J = 0; J < 3; ++J)
					{
						const int32 X = Nb[J];
						if (X != FDynamicMesh3::InvalidID && Comp[X] != Ci)
						{
							Votes.FindOrAdd(Label[X])++;
						}
					}
				}
				int32 NewL = INDEX_NONE, Best = 0;
				for (const TPair<int32, int32>& V : Votes)
				{
					if (V.Value > Best)
					{
						Best = V.Value;
						NewL = V.Key;
					}
				}
				if (NewL != INDEX_NONE && NewL != L)
				{
					for (const int32 T : Comps[Ci])
					{
						Label[T] = NewL;
					}
					bChanged = true;
				}
			}
			if (!bChanged)
			{
				break;
			}
		}
		// ── plates ──
		TMap<int32, TArray<int32>> ByLabel;
		for (const int32 T : All)
		{
			ByLabel.FindOrAdd(Label[T]).Add(T);
		}
		TMap<int32, int32> PieceOfLabel;
		for (const TPair<int32, TArray<int32>>& It : ByLabel)
		{
			FHeadPiece& Pc = Out.AddDefaulted_GetRef();
			BuildPlate(HeadSkin, It.Value, Label, It.Key, Ti, OutSign, P, Pc);
			if (Pc.Mesh.TriangleCount() == 0)
			{
				Out.Pop();
				continue;
			}
			PieceOfLabel.Add(It.Key, Out.Num() - 1);
			++St.Plates;
			St.PlateKg += Pc.MassKg;
		}
		// dense facial skin makes some plates 5-8k triangles: simplify (UV / material seams kept) so the pieces are cheap
		// to spawn, render and cut again - in parallel (the head waits for these pieces)
		if (P.MaxPieceTris > 0)
		{
			ParallelFor(Out.Num(), [&Out, &P](int32 I)
			{
				FDynamicMesh3& M = Out[I].Mesh;
				if (M.TriangleCount() > P.MaxPieceTris)
				{
					BRMeshOps::FDecimateParams Dp;
					Dp.TargetTris = P.MaxPieceTris * 3 / 4;
					Dp.MaxTris = P.MaxPieceTris;
					BRMeshOps::Decimate(M, Dp);
				}
			});
		}
		for (const FHeadPiece& Pc : Out)
		{
			St.Tris += Pc.Mesh.TriangleCount();
		}
		auto Reparent = [&Out]()
		{
			for (FHeadPiece& Pc : Out)
			{
				if (Pc.Mesh.HasAttributes() && Pc.Mesh.Attributes()->GetParentMesh() != &Pc.Mesh)
				{
					FDynamicMesh3 Tmp = MoveTemp(Pc.Mesh);   // the move constructor / assignment reparent the attribute set
					Pc.Mesh = MoveTemp(Tmp);
				}
			}
		};
		Reparent();
		// ── hair cards: each card triangle follows the plate of the nearest scalp triangle ──
		if (Hair && Hair->TriangleCount() > 0 && PieceOfLabel.Num() > 0)
		{
			const double Cell = 3.0;
			TMap<FIntVector, TArray<int32>> Grid;
			auto Key = [Cell](const FVector3d& Q) { return FIntVector(FMath::FloorToInt32(Q.X / Cell), FMath::FloorToInt32(Q.Y / Cell), FMath::FloorToInt32(Q.Z / Cell)); };
			for (const int32 T : All)
			{
				Grid.FindOrAdd(Key(Ti[T].C)).Add(T);
			}
			const FDynamicMeshAttributeSet* HA = Hair->Attributes();
			const FDynamicMeshNormalOverlay* HN = HA ? HA->PrimaryNormals() : nullptr;
			const FDynamicMeshUVOverlay* H0 = HA && HA->NumUVLayers() > 0 ? HA->GetUVLayer(0) : nullptr;
			const FDynamicMeshUVOverlay* H1 = HA && HA->NumUVLayers() > 1 ? HA->GetUVLayer(1) : nullptr;
			TArray<TMap<int32, int32>> VMap;
			VMap.SetNum(Out.Num());
			const FVector4f Black(0.f, 0.f, 0.f, 1.f);
			const FVector4f Cols[3] = { Black, Black, Black };
			for (const int32 T : Hair->TriangleIndicesItr())
			{
				const FVector3d C = Hair->GetTriCentroid(T);
				const FIntVector HK = Key(C);
				int32 Best = INDEX_NONE;
				double BestD = 1e18;
				for (int32 R = 1; R <= 2 && Best == INDEX_NONE; ++R)
				{
					for (int32 X = -R; X <= R; ++X)
					for (int32 Y = -R; Y <= R; ++Y)
					for (int32 Z = -R; Z <= R; ++Z)
					{
						if (const TArray<int32>* Cl = Grid.Find(HK + FIntVector(X, Y, Z)))
						{
							for (const int32 S : *Cl)
							{
								const double D = FVector3d::DistSquared(C, Ti[S].C);
								if (D < BestD) { BestD = D; Best = S; }
							}
						}
					}
				}
				const int32* Pi = Best != INDEX_NONE ? PieceOfLabel.Find(Label[Best]) : nullptr;
				if (!Pi)
				{
					continue;   // a stray card far from any scalp triangle
				}
				FDynamicMesh3& M = Out[*Pi].Mesh;
				const FIndex3i V = Hair->GetTriangle(T);
				int32 Nv[3];
				for (int32 J = 0; J < 3; ++J)
				{
					int32* F = VMap[*Pi].Find(V[J]);
					Nv[J] = F ? *F : VMap[*Pi].Add(V[J], M.AppendVertex(Hair->GetVertex(V[J])));
				}
				FVector3f N[3] = { FVector3f(0, 0, 1), FVector3f(0, 0, 1), FVector3f(0, 0, 1) };
				FVector2f A0[3] = { FVector2f::ZeroVector, FVector2f::ZeroVector, FVector2f::ZeroVector };
				FVector2f A1[3] = { FVector2f::ZeroVector, FVector2f::ZeroVector, FVector2f::ZeroVector };
				if (HN && HN->IsSetTriangle(T)) { const FIndex3i E = HN->GetTriangle(T); for (int32 J = 0; J < 3; ++J) N[J] = HN->GetElement(E[J]); }
				if (H0 && H0->IsSetTriangle(T)) { const FIndex3i E = H0->GetTriangle(T); for (int32 J = 0; J < 3; ++J) A0[J] = H0->GetElement(E[J]); }
				if (H1 && H1->IsSetTriangle(T)) { const FIndex3i E = H1->GetTriangle(T); for (int32 J = 0; J < 3; ++J) A1[J] = H1->GetElement(E[J]); }
				if (AddTri(M, Nv[0], Nv[1], Nv[2], P.MatHair, N, A0, A1, FVector2f(1.f, 0.f), Cols) >= 0)
				{
					++St.HairTris;
					++St.Tris;
				}
			}
		}
		// ── brain pieces, packed (little overlap) around the cranial centre ──
		const int32 NB = FMath::Clamp(P.BrainPieces, 0, 16);
		if (NB > 0 && P.BrainKg > 0.0)
		{
			TArray<double> Share;
			double Sum = 0.0;
			for (int32 I = 0; I < NB; ++I)
			{
				Share.Add(0.6 + 0.8 * Rng.FRand());
				Sum += Share.Last();
			}
			TArray<FVector3d> Placed;
			TArray<double> Radii;
			// the cranial cavity sits above / behind the surface centroid (face + neck pull the centroid down / forward)
			const FVector3d Up = P.Up.GetSafeNormal(1e-6, FVector3d::ZAxisVector);   // the head's own up axis (posed)
			const FVector3d Cc = Ctr + Up * P.BrainUpCm;
			for (int32 I = 0; I < NB; ++I)
			{
				const double Kg = P.BrainKg * Share[I] / Sum;
				const double Vol = Kg / FMath::Max(100.0, P.BrainDensity) * 1e6;   // cm3
				const double R = FMath::Pow(3.0 * Vol / (4.0 * UE_DOUBLE_PI * FMath::Max(0.3, P.BrainSquash)), 1.0 / 3.0);
				FVector3d Best = Cc;
				double BestScore = -1e18;
				for (int32 Try = 0; Try < 24; ++Try)
				{
					const FVector3d Q = Cc + FVector3d(Rng.FRandRange(-1, 1) * 4.5, Rng.FRandRange(-1, 1) * 5.0, Rng.FRandRange(-1, 1) * 3.5);
					double MinGap = 1e9;
					for (int32 J = 0; J < Placed.Num(); ++J)
					{
						MinGap = FMath::Min(MinGap, FVector3d::Dist(Q, Placed[J]) - (R + Radii[J]));
					}
					const double Score = MinGap - 0.15 * FVector3d::Dist(Q, Cc);
					if (Score > BestScore)
					{
						BestScore = Score;
						Best = Q;
					}
				}
				Placed.Add(Best);
				Radii.Add(R);
				FHeadPiece& Pc = Out.AddDefaulted_GetRef();
				BuildBrainBlob(Best, R, P.BrainSquash, P.Seed * 7919u + I, P.MatBrain, Pc);
				Pc.MassKg = Kg;
				++St.Brain;
				St.BrainKg += Kg;
				St.Tris += Pc.Mesh.TriangleCount();
			}
		}
		Reparent();
		if (Stats)
		{
			*Stats = St;
		}
		return Out.Num() > 0;
	}
}
