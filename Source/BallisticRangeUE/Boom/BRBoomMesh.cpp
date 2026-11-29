#include "Boom/BRBoomMesh.h"

#include "Async/ParallelFor.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "MeshDescription.h"
#include "PhysicsEngine/BodySetup.h"
#include "StaticMeshAttributes.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshNormals.h"

namespace
{
float Hash01(uint32 X)
{
	X ^= X >> 16; X *= 0x7feb352dU; X ^= X >> 15; X *= 0x846ca68bU; X ^= X >> 16;
	return static_cast<float>(X & 0xFFFFFFu) / 16777216.0f;
}
FVector3f HashDir(uint32 S)
{
	const float Z = Hash01(S * 3u + 1u) * 2.0f - 1.0f;
	const float A = Hash01(S * 3u + 2u) * 2.0f * PI;
	const float R = FMath::Sqrt(FMath::Max(0.0f, 1.0f - Z * Z));
	return FVector3f(R * FMath::Cos(A), R * FMath::Sin(A), Z);
}
/** BoomMeshSmooth noise on the unit sphere (sum of plane waves), ~[-1, 1]. */
float SNoise(const FVector3f& D, int32 Seed, float Freq, int32 K = 6)
{
	float S = 0.0f;
	for (int32 I = 0; I < K; ++I)
	{
		const FVector3f W = HashDir(static_cast<uint32>(Seed) * 131u + I);
		S += FMath::Sin(Freq * FVector3f::DotProduct(D, W) + Hash01(static_cast<uint32>(Seed) * 977u + I) * 2.0f * PI);
	}
	return S / FMath::Sqrt(static_cast<float>(K));
}
float BoomMeshSmooth(float A, float B, float X)
{
	const float T = FMath::Clamp((X - A) / (B - A), 0.0f, 1.0f);
	return T * T * (3.0f - 2.0f * T);
}
FVector3f BoomMeshAnyPerp(const FVector3f& N)
{
	const FVector3f A = FMath::Abs(N.Z) < 0.9f ? FVector3f(0, 0, 1) : FVector3f(1, 0, 0);
	return FVector3f::CrossProduct(N, A).GetSafeNormal();
}
FVector2f FleshUV(const FVector3f& P, const FVector3f& N)
{
	// planar projection on the dominant axis of the normal, 12 cm per tile
	const FVector3f A(FMath::Abs(N.X), FMath::Abs(N.Y), FMath::Abs(N.Z));
	if (A.X >= A.Y && A.X >= A.Z) return FVector2f(P.Y, P.Z) / 12.0f;
	if (A.Y >= A.Z) return FVector2f(P.X, P.Z) / 12.0f;
	return FVector2f(P.X, P.Y) / 12.0f;
}
constexpr float GDensity = 0.95f;   // g/cm3 (watermelon floats just)
}

namespace BRBoomMesh
{
double MeshVolumeCm3(const UE::Geometry::FDynamicMesh3& M)
{
	double V = 0.0;
	for (const int32 T : M.TriangleIndicesItr())
	{
		FVector3d A, B, C;
		M.GetTriVertices(T, A, B, C);
		V += A.Dot(B.Cross(C));
	}
	return FMath::Abs(V) / 6.0;
}

// ─── builder ─────────────────────────────────────────────────────────────────────────────────────────────────────────
int32 FBuilder::Add(const FVector3f& P, const FVector3f& N, const FVector2f& UV0, const FVector2f& UV1, const FLinearColor& C)
{
	FVert X;
	X.P = P; X.N = N.GetSafeNormal(); X.UV0 = UV0; X.UV1 = UV1; X.C = C;
	return V.Add(X);
}

void FBuilder::Tri(int32 S, int32 A, int32 B, int32 C)
{
	const FVector3f& Pa = V[A].P;
	const FVector3f Ng = FVector3f::CrossProduct(V[C].P - Pa, V[B].P - Pa);   // UE winding (StaticMeshOperations)
	if (Ng.SizeSquared() < 1e-10f)
	{
		return;
	}
	TArray<int32>& T = Sections[S];
	if (FVector3f::DotProduct(Ng, V[A].N + V[B].N + V[C].N) >= 0.0f)
	{
		T.Add(A); T.Add(B); T.Add(C);
	}
	else
	{
		T.Add(A); T.Add(C); T.Add(B);
	}
}

int32 FBuilder::NumTris() const
{
	int32 N = 0;
	for (const TArray<int32>& S : Sections) N += S.Num() / 3;
	return N;
}

FBox3f FBuilder::Bounds() const
{
	FBox3f B(ForceInit);
	for (const FVert& X : V) B += X.P;
	return B;
}

void FBuilder::Reframe(const FVector3f& O, const FVector3f& X, const FVector3f& Y, const FVector3f& Z)
{
	for (FVert& Vx : V)
	{
		const FVector3f D = Vx.P - O;
		Vx.P = FVector3f(FVector3f::DotProduct(D, X), FVector3f::DotProduct(D, Y), FVector3f::DotProduct(D, Z));
		Vx.N = FVector3f(FVector3f::DotProduct(Vx.N, X), FVector3f::DotProduct(Vx.N, Y), FVector3f::DotProduct(Vx.N, Z));
	}
}

UStaticMesh* FBuilder::Build(UObject* Outer, const TArray<UMaterialInterface*>& Mats, const FVector& BoxHalfCm, const FVector& BoxCentre, bool bCpuAccess) const
{
	if (NumTris() == 0)
	{
		return nullptr;
	}
	// tangents from UV0 (UE convention: sign = det(T, B, N))
	TArray<FVector3f> Tg, Bg;
	Tg.SetNumZeroed(V.Num());
	Bg.SetNumZeroed(V.Num());
	for (const TArray<int32>& S : Sections)
	{
		for (int32 I = 0; I + 2 < S.Num(); I += 3)
		{
			const FVert& A = V[S[I]]; const FVert& B = V[S[I + 1]]; const FVert& C = V[S[I + 2]];
			const FVector3f D1 = B.P - A.P, D2 = C.P - A.P;
			const FVector2f U1 = B.UV0 - A.UV0, U2 = C.UV0 - A.UV0;
			const float Det = U1.X * U2.Y - U2.X * U1.Y;
			if (FMath::Abs(Det) < 1e-12f)
			{
				continue;
			}
			const float R = 1.0f / Det;
			const FVector3f T = (D1 * U2.Y - D2 * U1.Y) * R;
			const FVector3f Bv = (D2 * U1.X - D1 * U2.X) * R;
			for (int32 K = 0; K < 3; ++K)
			{
				Tg[S[I + K]] += T;
				Bg[S[I + K]] += Bv;
			}
		}
	}
	FMeshDescription MD;
	FStaticMeshAttributes Attr(MD);
	Attr.Register();
	TVertexAttributesRef<FVector3f> Pos = Attr.GetVertexPositions();
	TVertexInstanceAttributesRef<FVector3f> Nrm = Attr.GetVertexInstanceNormals();
	TVertexInstanceAttributesRef<FVector3f> Tan = Attr.GetVertexInstanceTangents();
	TVertexInstanceAttributesRef<float> Sgn = Attr.GetVertexInstanceBinormalSigns();
	TVertexInstanceAttributesRef<FVector4f> Col = Attr.GetVertexInstanceColors();
	TVertexInstanceAttributesRef<FVector2f> UVs = Attr.GetVertexInstanceUVs();
	UVs.SetNumChannels(3);
	TPolygonGroupAttributesRef<FName> Slots = Attr.GetPolygonGroupMaterialSlotNames();
	MD.ReserveNewVertices(V.Num());
	MD.ReserveNewVertexInstances(V.Num());
	MD.ReserveNewTriangles(NumTris());
	MD.ReserveNewPolygons(NumTris());
	TArray<FVertexInstanceID> Vi;
	Vi.SetNum(V.Num());
	for (int32 I = 0; I < V.Num(); ++I)
	{
		const FVert& X = V[I];
		const FVertexID Id = MD.CreateVertex();
		Pos[Id] = X.P;
		const FVertexInstanceID In = MD.CreateVertexInstance(Id);
		Vi[I] = In;
		FVector3f T = Tg[I] - X.N * FVector3f::DotProduct(X.N, Tg[I]);
		if (!T.Normalize())
		{
			T = BoomMeshAnyPerp(X.N);
		}
		Nrm[In] = X.N;
		Tan[In] = T;
		Sgn[In] = FVector3f::DotProduct(FVector3f::CrossProduct(X.N, T), Bg[I]) < 0.0f ? -1.0f : 1.0f;
		// vertex colours are sRGB-encoded by the build: store the decode so the shader sees C as given
		auto Dec = [](float C) { C = FMath::Clamp(C, 0.0f, 1.0f); return C <= 0.04045f ? C / 12.92f : FMath::Pow((C + 0.055f) / 1.055f, 2.4f); };
		Col[In] = FVector4f(Dec(X.C.R), Dec(X.C.G), Dec(X.C.B), X.C.A);
		UVs.Set(In, 0, X.UV0);
		UVs.Set(In, 1, X.UV1);
		UVs.Set(In, 2, FVector2f(X.C.R, X.C.G));   // layer / wetness at full (half-float) precision
	}
	TArray<FName> SlotNames;
	for (int32 S = 0; S < Sections.Num(); ++S)
	{
		const FPolygonGroupID G = MD.CreatePolygonGroup();
		const FName Nm(*FString::Printf(TEXT("S%d"), S));
		Slots[G] = Nm;
		SlotNames.Add(Nm);
		const TArray<int32>& T = Sections[S];
		for (int32 I = 0; I + 2 < T.Num(); I += 3)
		{
			const FVertexInstanceID Tri[3] = {Vi[T[I]], Vi[T[I + 1]], Vi[T[I + 2]]};
			MD.CreateTriangle(G, MakeArrayView(Tri, 3));
		}
	}
	UStaticMesh* M = NewObject<UStaticMesh>(Outer, NAME_None, RF_Transient);
	for (int32 S = 0; S < Sections.Num(); ++S)
	{
		M->GetStaticMaterials().Add(FStaticMaterial(Mats.IsValidIndex(S) ? Mats[S] : (Mats.Num() > 0 ? Mats[0] : nullptr), SlotNames[S], SlotNames[S]));
	}
	UStaticMesh::FBuildMeshDescriptionsParams P;
	P.bMarkPackageDirty = false;
	P.bCommitMeshDescription = false;
	P.bFastBuild = true;
	P.bAllowCpuAccess = bCpuAccess;
	P.bBuildSimpleCollision = false;
	TArray<const FMeshDescription*> Lods;
	Lods.Add(&MD);
	if (!M->BuildFromMeshDescriptions(Lods, P))
	{
		return nullptr;
	}
	if (!BoxHalfCm.IsNearlyZero())
	{
		M->CreateBodySetup();
		if (UBodySetup* Bs = M->GetBodySetup())
		{
			FKBoxElem Box(BoxHalfCm.X * 2.0f, BoxHalfCm.Y * 2.0f, BoxHalfCm.Z * 2.0f);
			Box.Center = BoxCentre;
			Bs->AggGeom.BoxElems.Add(Box);
			Bs->CollisionTraceFlag = CTF_UseSimpleAsComplex;
			Bs->bNeverNeedsCookedCollisionData = true;
			Bs->CreatePhysicsMeshes();
		}
	}
	return M;
}

// ─── watermelon ──────────────────────────────────────────────────────────────────────────────────────────────────────
void PaintTornFaces(UE::Geometry::FDynamicMesh3& M, const FMelonShape& S, const FTransform& ToShape, int32 InteriorMat, float Wet)
{
	using namespace UE::Geometry;
	FDynamicMeshAttributeSet* A = M.Attributes();
	if (!A || !A->HasMaterialID() || InteriorMat <= 0)
	{
		return;
	}
	FDynamicMeshMaterialAttribute* Mid = A->GetMaterialID();
	FDynamicMeshUVOverlay* U2 = A->NumUVLayers() > 2 ? A->GetUVLayer(2) : nullptr;
	FDynamicMeshColorOverlay* Col = A->HasPrimaryColors() ? A->PrimaryColors() : nullptr;
	FDynamicMeshNormalOverlay* No = A->PrimaryNormals();
	TArray<int32> Tris;
	for (const int32 T : M.TriangleIndicesItr())
	{
		if (Mid->GetValue(T) == InteriorMat)
		{
			Tris.Add(T);
		}
	}
	if (Tris.Num() == 0)
	{
		return;
	}
	// radial layer per vertex of the torn faces + area-weighted normal over the torn faces only
	TMap<int32, float> Lr;
	TMap<int32, FVector3d> Nacc;
	Lr.Reserve(Tris.Num());
	Nacc.Reserve(Tris.Num());
	for (const int32 T : Tris)
	{
		const FIndex3i V = M.GetTriangle(T);
		const FVector3d Pa = M.GetVertex(V.A), Pb = M.GetVertex(V.B), Pc = M.GetVertex(V.C);
		const FVector3d Nw = (Pb - Pa).Cross(Pc - Pa);   // |Nw| = 2 x area
		for (int32 K = 0; K < 3; ++K)
		{
			Nacc.FindOrAdd(V[K], FVector3d::Zero()) += Nw;
			if (!Lr.Contains(V[K]))
			{
				const FVector3f Ps(ToShape.TransformPosition(FVector(M.GetVertex(V[K]))));
				const float R = Ps.Size();
				const float Rs = R > 1e-3f ? MelonRadius(S, Ps / R) : 1.0f;
				Lr.Add(V[K], FMath::Clamp(R / FMath::Max(Rs, 1.0f), 0.3f, 0.99f));
			}
		}
	}
	TMap<int32, int32> NElem;
	NElem.Reserve(Nacc.Num());
	for (const int32 T : Tris)
	{
		const FIndex3i V = M.GetTriangle(T);
		if (U2 && U2->IsSetTriangle(T))
		{
			const FIndex3i E = U2->GetTriangle(T);
			for (int32 K = 0; K < 3; ++K) U2->SetElement(E[K], FVector2f(Lr[V[K]], Wet));
		}
		if (Col && Col->IsSetTriangle(T))
		{
			const FIndex3i E = Col->GetTriangle(T);
			for (int32 K = 0; K < 3; ++K) Col->SetElement(E[K], FVector4f(Lr[V[K]], Wet, 0.0f, 1.0f));
		}
		if (No)
		{
			FIndex3i En;
			for (int32 K = 0; K < 3; ++K)
			{
				if (const int32* F = NElem.Find(V[K]))
				{
					En[K] = *F;
				}
				else
				{
					const FVector3d N = Nacc[V[K]].GetSafeNormal();
					En[K] = No->AppendElement(FVector3f(N.IsNearlyZero() ? FVector3d::UnitZ() : N));
					NElem.Add(V[K], En[K]);
				}
			}
			No->SetTriangle(T, En);   // frees the old (now unused) elements
		}
		Mid->SetValue(T, 0);
	}
}

float MelonRadius(const FMelonShape& S, const FVector3f& D)
{
	const float Re = 1.0f / FMath::Sqrt(FMath::Square(D.X / S.A) + FMath::Square(D.Y / S.B) + FMath::Square(D.Z / S.C));
	const float Lump = 1.0f + 0.016f * SNoise(D, S.Seed, 3.0f) + 0.007f * SNoise(D, S.Seed + 7, 7.0f);
	const float Flat = 1.0f - 0.035f * BoomMeshSmooth(0.80f, 1.0f, -D.Z);   // field-spot side is a little flattened
	return Re * Lump * Flat;
}

float MelonVolumeCm3(const FMelonShape& S)
{
	return 4.0f / 3.0f * PI * S.A * S.B * S.C;
}

bool RayMelon(const FMelonShape& S, const FVector3f& O, const FVector3f& D, float& T0, float& T1)
{
	const FVector3f K(1.0f / S.A, 1.0f / S.B, 1.0f / S.C);
	const FVector3f Os = O * K, Ds = D * K;
	const float A = FVector3f::DotProduct(Ds, Ds);
	const float B = 2.0f * FVector3f::DotProduct(Os, Ds);
	const float C = FVector3f::DotProduct(Os, Os) - 1.0f;
	const float Disc = B * B - 4.0f * A * C;
	if (Disc <= 0.0f || A < 1e-12f)
	{
		return false;
	}
	const float Sq = FMath::Sqrt(Disc);
	T0 = (-B - Sq) / (2.0f * A);
	T1 = (-B + Sq) / (2.0f * A);
	return T1 > 0.0f;
}

namespace
{
struct FBoomMeshSurf
{
	FVector3f P;
	float Layer = 1.0f, Wet = 0.0f, Dark = 0.0f;
};
FBoomMeshSurf DentPoint(float R0, const FVector3f& D, const TArray<FDent>& Dents)
{
	float R = R0, Wet = 0.0f, Dark = 0.0f, Flap = 0.0f;
	for (const FDent& Dt : Dents)
	{
		const float Ca = FMath::Clamp(FVector3f::DotProduct(D, Dt.Dir), -1.0f, 1.0f);
		const float Sd = FMath::Acos(Ca) * R0;   // surface distance from the hole centre
		const FVector3f U = BoomMeshAnyPerp(Dt.Dir), W = FVector3f::CrossProduct(Dt.Dir, U);
		const float Az = FMath::Atan2(FVector3f::DotProduct(D, W), FVector3f::DotProduct(D, U));
		const float Ph = Hash01(Dt.Seed * 7u + 3u) * 6.283f;
		const float Rag = 1.0f + 0.22f * FMath::Sin(3.0f * Az + Ph) + 0.14f * FMath::Sin(7.0f * Az + Ph * 1.7f) + 0.08f * FMath::Sin(13.0f * Az + Ph * 2.3f);
		const float Rc = Dt.RadCm * FMath::Max(0.4f, Rag);
		if (Sd < Rc)
		{
			const float K = Sd / Rc;
			R -= Dt.DepthCm * FMath::Pow(FMath::Max(0.0f, 1.0f - K * K), 0.55f);
			Dark = FMath::Max(Dark, Dt.Dark * BoomMeshSmooth(0.6f, 0.0f, K));
		}
		else if (Dt.Flap > 0.0f && Sd < Rc * 1.6f)
		{
			const float K = (Sd - Rc) / (0.6f * Rc);
			Flap = FMath::Max(Flap, Dt.Flap * FMath::Sin(K * PI) * (0.55f + 0.45f * FMath::Sin(5.0f * Az + Ph)));
		}
		if (Dt.Wet > 0.0f)
		{
			Wet = FMath::Max(Wet, Dt.Wet * FMath::Exp(-FMath::Max(0.0f, Sd - Rc) / (Rc * 0.9f + 0.5f)));
			// juice running down from the hole
			const FVector3f Rel = D - Dt.Dir;
			const float Down = FVector3f::DotProduct(Rel, Dt.DownLocal);
			if (Down > 0.0f)
			{
				const float Lat = (Rel - Dt.DownLocal * Down).Size();
				const float Wid = (0.05f + 0.03f * FMath::Sin(Down * 23.0f + Ph)) * FMath::Max(0.6f, Dt.RadCm / 3.0f);
				Wet = FMath::Max(Wet, Dt.Wet * 0.85f * BoomMeshSmooth(Wid, Wid * 0.4f, Lat) * FMath::Exp(-Down / 0.7f));
			}
		}
	}
	FBoomMeshSurf O;
	R += Flap;
	O.P = D * R;
	O.Layer = FMath::Min(1.0f, R / R0);
	O.Wet = FMath::Clamp(Wet, 0.0f, 1.0f);
	O.Dark = FMath::Clamp(Dark, 0.0f, 1.0f);
	return O;
}
FBoomMeshSurf MelonPoint(const FMelonShape& S, const TArray<FDent>& Dents, const FVector3f& D)
{
	return DentPoint(MelonRadius(S, D), D, Dents);
}
FVector3f GridDir(int32 I, int32 J, int32 NT, int32 NP)
{
	const float Th = PI * I / NT, Ph = 2.0f * PI * J / NP;
	return FVector3f(FMath::Cos(Th), FMath::Sin(Th) * FMath::Cos(Ph), FMath::Sin(Th) * FMath::Sin(Ph));
}
}

UStaticMesh* BuildMelon(UObject* Outer, UMaterialInterface* Mat, const FMelonShape& S, const TArray<FDent>& Dents, int32 NT, int32 NP)
{
	FBuilder B(1);
	MelonBuilder(B, S, Dents, NT, NP, FVector3f::ZeroVector);
	return B.Build(Outer, {Mat});
}

void MelonBuilder(FBuilder& B, const FMelonShape& S, const TArray<FDent>& Dents, int32 NT, int32 NP, const FVector3f& Offset)
{
	TArray<FBoomMeshSurf> G;
	G.SetNum((NT + 1) * (NP + 1));
	for (int32 I = 0; I <= NT; ++I)
	{
		for (int32 J = 0; J <= NP; ++J)
		{
			G[I * (NP + 1) + J] = MelonPoint(S, Dents, GridDir(I, J % NP, NT, NP));
		}
	}
	auto At = [&](int32 I, int32 J) -> const FVector3f& { J = (J % NP + NP) % NP; return G[FMath::Clamp(I, 0, NT) * (NP + 1) + J].P; };
	TArray<int32> Idx;
	Idx.SetNum(G.Num());
	for (int32 I = 0; I <= NT; ++I)
	{
		for (int32 J = 0; J <= NP; ++J)
		{
			const FBoomMeshSurf& X = G[I * (NP + 1) + J];
			FVector3f N;
			if (I == 0 || I == NT)
			{
				N = FVector3f(I == 0 ? 1.0f : -1.0f, 0, 0);
			}
			else
			{
				const FVector3f Dt = At(I + 1, J) - At(I - 1, J);
				const FVector3f Dp = At(I, J + 1) - At(I, J - 1);
				N = FVector3f::CrossProduct(Dt, Dp).GetSafeNormal();
				if (FVector3f::DotProduct(N, X.P) < 0.0f && X.Layer > 0.9f)
				{
					N = -N;
				}
				if (FVector3f::DotProduct(N, GridDir(I, J % NP, NT, NP)) < 0.0f)
				{
					N = -N;   // cavity walls: still "outward" relative to the opening
				}
			}
			Idx[I * (NP + 1) + J] = B.Add(X.P + Offset, N, FVector2f(static_cast<float>(J) / NP, static_cast<float>(I) / NT), FleshUV(X.P, N),
			                              FLinearColor(X.Layer, X.Wet, X.Dark, 1.0f));
		}
	}
	for (int32 I = 0; I < NT; ++I)
	{
		for (int32 J = 0; J < NP; ++J)
		{
			const int32 A = Idx[I * (NP + 1) + J], Bq = Idx[(I + 1) * (NP + 1) + J], C = Idx[(I + 1) * (NP + 1) + J + 1], D = Idx[I * (NP + 1) + J + 1];
			B.Tri(0, A, Bq, C);
			B.Tri(0, A, C, D);
		}
	}
}

void BuildShells(const FMelonShape& S, int32 NumShells, float FleshAttach01, float RindCm, const FVector3f& BiasDir, float BiasK, int32 Seed,
                 TArray<FPiece>& Out, const FShellOpts& Opts)
{
	// Pure geometry (WAVE 3): no UObject, no static mesh build. The grid samples are computed once (they were re-evaluated
	// up to ~10 times per vertex before) and the regions are built in parallel; each region becomes a closed, welded
	// FDynamicMesh3 in its own piece frame (the body frame of the debris piece).
	const int32 NT = 26, NP = 36;
	NumShells = FMath::Clamp(NumShells, 2, 40);
	TArray<FVector3f> Seeds;
	for (int32 K = 0; K < NumShells; ++K)
	{
		FVector3f D = HashDir(static_cast<uint32>(Seed) * 61u + K);
		D = (D + BiasDir * BiasK * Hash01(Seed * 5u + K)).GetSafeNormal();
		Seeds.Add(D);
	}
	// cell -> region (noisy Voronoi: torn, irregular rind edges)
	TArray<int32> Reg;
	Reg.SetNum(NT * NP);
	ParallelFor(NT, [&](int32 I)
	{
		for (int32 J = 0; J < NP; ++J)
		{
			const float Th = PI * (I + 0.5f) / NT, Ph = 2.0f * PI * (J + 0.5f) / NP;
			const FVector3f D(FMath::Cos(Th), FMath::Sin(Th) * FMath::Cos(Ph), FMath::Sin(Th) * FMath::Sin(Ph));
			float Best = 1e9f;
			int32 Bi = 0;
			for (int32 K = 0; K < Seeds.Num(); ++K)
			{
				const float A = FMath::Acos(FMath::Clamp(FVector3f::DotProduct(D, Seeds[K]), -1.0f, 1.0f)) * (1.0f + 0.28f * SNoise(D, Seed + K * 13, 9.0f, 4));
				if (A < Best)
				{
					Best = A; Bi = K;
				}
			}
			Reg[I * NP + J] = Bi;
		}
	});
	// keep every shell a closed 2-manifold: (a) each pole cap row belongs to ONE region (a cap split between regions puts
	// several walls on the pole's single vertical edge); (b) no region touches itself only diagonally (two cells meeting at
	// a corner put 4 walls on one edge). The diagonal cell is merged into the region instead.
	for (const int32 Row : {0, NT - 1})
	{
		TMap<int32, int32> Count;
		for (int32 J = 0; J < NP; ++J) Count.FindOrAdd(Reg[Row * NP + J])++;
		int32 Best = Reg[Row * NP], BestN = -1;
		for (const TPair<int32, int32>& C : Count)
		{
			if (C.Value > BestN) { BestN = C.Value; Best = C.Key; }
		}
		for (int32 J = 0; J < NP; ++J) Reg[Row * NP + J] = Best;
	}
	for (int32 Pass = 0; Pass < 12; ++Pass)
	{
		bool bChanged = false;
		for (int32 I = 0; I + 1 < NT; ++I)
		{
			for (int32 J = 0; J < NP; ++J)
			{
				const int32 J1 = (J + 1) % NP;
				int32& A = Reg[I * NP + J];
				int32& B = Reg[I * NP + J1];
				int32& C = Reg[(I + 1) * NP + J];
				int32& D = Reg[(I + 1) * NP + J1];
				if (A == D && B != A && C != A)
				{
					(I == 0 ? C : B) = A;   // never touch a pole row
					bChanged = true;
				}
				else if (B == C && A != B && D != B)
				{
					(I == 0 ? D : A) = B;
					bChanged = true;
				}
			}
		}
		if (!bChanged)
		{
			break;
		}
	}
	const TArray<FDent> NoDents;
	auto Wrap = [NP](int32 J) { return (J % NP + NP) % NP; };
	// rim staircase: a grid vertex where three cells of one piece meet one cell of another is a step of the lat-long grid
	// -> moved toward the odd cell's centre (shared by every piece: they still fit), so torn rims run diagonally
	TArray<FVector2f> Cut;
	Cut.SetNumZeroed((NT + 1) * NP);
	if (Opts.CornerCut > 0.0f)
	{
		for (int32 I = 1; I < NT; ++I)
		{
			for (int32 J = 0; J < NP; ++J)
			{
				const int32 C[4] = {Reg[(I - 1) * NP + Wrap(J - 1)], Reg[(I - 1) * NP + J], Reg[I * NP + Wrap(J - 1)], Reg[I * NP + J]};
				const FVector2f Dir[4] = {{-1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}};   // (dI, dJ) toward each cell
				for (int32 K = 0; K < 4; ++K)
				{
					const int32 A = C[(K + 1) % 4], B = C[(K + 2) % 4], D = C[(K + 3) % 4];
					if (C[K] != A && A == B && B == D)
					{
						Cut[I * NP + J] = Dir[K] * Opts.CornerCut;
						break;
					}
				}
			}
		}
	}
	// jittered grid directions (shared by neighbouring pieces, so they still fit): torn, irregular rind edges
	auto JDir = [&](int32 I, int32 J)
	{
		J = Wrap(J);
		if (I <= 0 || I >= NT)
		{
			return GridDir(I, J, NT, NP);
		}
		const FVector2f Cc = Cut[I * NP + J];
		const float Jk = Cc.IsNearlyZero() ? 0.42f : 0.15f;   // a cut corner keeps little jitter (no folded cells)
		const float Th = PI * (I + Cc.X + Jk * (Hash01(Seed * 7919u + I * 131u + J) * 2.0f - 1.0f)) / NT;
		const float Ph = 2.0f * PI * (J + Cc.Y + Jk * (Hash01(Seed * 104729u + I * 31u + J * 7u) * 2.0f - 1.0f)) / NP;
		return FVector3f(FMath::Cos(Th), FMath::Sin(Th) * FMath::Cos(Ph), FMath::Sin(Th) * FMath::Sin(Ph));
	};
	// torn flesh: smooth 3D vector noise (two octaves, ~18 / ~6 cm) displacing the inner wall rows tangentially; a function
	// of the position only, so the two walls of an edge (one per piece) stay together
	FVector3f TearW[3][4];
	float TearPh[3][4][2];
	for (int32 A = 0; A < 3; ++A)
	{
		for (int32 K = 0; K < 4; ++K)
		{
			TearW[A][K] = HashDir(static_cast<uint32>(Seed) * 17u + A * 31u + K + 900u);
			TearPh[A][K][0] = Hash01(Seed * 13u + A * 7u + K) * 6.283f;
			TearPh[A][K][1] = Hash01(Seed * 29u + A * 5u + K) * 6.283f;
		}
	}
	auto TearVec = [&TearW, &TearPh](const FVector3f& P)
	{
		FVector3f V;
		for (int32 A = 0; A < 3; ++A)
		{
			float Sum = 0.0f;
			for (int32 K = 0; K < 4; ++K)
			{
				const float Dp = FVector3f::DotProduct(P, TearW[A][K]);
				Sum += FMath::Sin(Dp * 0.35f + TearPh[A][K][0]) + 0.45f * FMath::Sin(Dp * 1.1f + TearPh[A][K][1]);
			}
			V[A] = Sum / 3.0f;
		}
		return V;
	};
	// grid samples: outer surface point + rind / attached flesh thickness per grid vertex (wrapped J: seams match)
	TArray<FVector3f> OuterG;
	TArray<float> ThickG;
	OuterG.SetNum((NT + 1) * NP);
	ThickG.SetNum((NT + 1) * NP);
	ParallelFor(NT + 1, [&](int32 I)
	{
		for (int32 J = 0; J < NP; ++J)
		{
			OuterG[I * NP + J] = MelonPoint(S, NoDents, JDir(I, J)).P;
			const FVector3f D = GridDir(I, J, NT, NP);
			const float R0 = MelonRadius(S, D);
			float F = FleshAttach01 * R0 * FMath::Clamp(0.65f + 0.45f * SNoise(D, Seed + 99, 5.0f, 4), 0.15f, 1.1f);
			F *= 1.0f + Opts.RaggedK * 2.0f * SNoise(D, Seed + 211, 13.0f, 4);   // torn, lumpy flesh underside
			const int32 Jh = (I == 0 || I == NT) ? 0 : J;   // the pole is ONE point: same thickness for every J there
			ThickG[I * NP + J] = FMath::Clamp(RindCm * (0.85f + 0.3f * Hash01(Seed + I * 37 + Jh)) + F, RindCm * 0.7f, R0 * FMath::Clamp(Opts.MaxAttach, 0.1f, 0.92f));
		}
	});
	auto OuterP = [&](int32 I, int32 J) -> const FVector3f& { return OuterG[FMath::Clamp(I, 0, NT) * NP + Wrap(J)]; };
	auto Thick = [&](int32 I, int32 J) { return ThickG[FMath::Clamp(I, 0, NT) * NP + Wrap(J)]; };
	TArray<FPiece> Slots;
	Slots.SetNum(Seeds.Num());
	TArray<uint8> Ok;
	Ok.Init(0, Seeds.Num());
	ParallelFor(Seeds.Num(), [&](int32 K)
	{
		FBuilder B(1);
		TMap<int32, int32> OutV, InV;
		int32 Cells = 0;
		float ThSum = 0.0f;
		auto Key = [&](int32 I, int32 J) { return I * (NP + 1) + Wrap(J); };
		auto GetOuter = [&](int32 I, int32 J)
		{
			const int32 Kk = Key(I, J);
			if (const int32* F = OutV.Find(Kk)) return *F;
			const FVector3f P = OuterP(I, J);
			const FVector3f N = P.GetSafeNormal();
			const int32 Id = B.Add(P, N, FVector2f(static_cast<float>(J) / NP, static_cast<float>(I) / NT), FleshUV(P, N), FLinearColor(1, 0, 0, 1));
			OutV.Add(Kk, Id);
			return Id;
		};
		auto GetInner = [&](int32 I, int32 J)
		{
			const int32 Kk = Key(I, J);
			if (const int32* F = InV.Find(Kk)) return *F;
			const FVector3f Po = OuterP(I, J);
			const FVector3f D = Po.GetSafeNormal();
			const float R = Po.Size();
			const float T = Thick(I, J);
			const FVector3f P = D * (R - T);
			const int32 Id = B.Add(P, -D, FVector2f(static_cast<float>(J) / NP, static_cast<float>(I) / NT), FleshUV(P, D), FLinearColor((R - T) / R, 0.5f, 0, 1));
			InV.Add(Kk, Id);
			return Id;
		};
		for (int32 I = 0; I < NT; ++I)
		{
			for (int32 J = 0; J < NP; ++J)
			{
				if (Reg[I * NP + J] != K)
				{
					continue;
				}
				++Cells;
				ThSum += Thick(I, J);
				const int32 C[4][2] = {{I, J}, {I + 1, J}, {I + 1, J + 1}, {I, J + 1}};
				B.Quad(0, GetOuter(C[0][0], C[0][1]), GetOuter(C[1][0], C[1][1]), GetOuter(C[2][0], C[2][1]), GetOuter(C[3][0], C[3][1]));
				B.Quad(0, GetInner(C[0][0], C[0][1]), GetInner(C[1][0], C[1][1]), GetInner(C[2][0], C[2][1]), GetInner(C[3][0], C[3][1]));
				const FVector3f Pa = OuterP(I, J), Pb = OuterP(I + 1, J), Pc = OuterP(I + 1, J + 1), Pd = OuterP(I, J + 1);
				// walls on the region boundary (edges toward a cell of another piece)
				const int32 Nb[4][2] = {{I - 1, J}, {I, J + 1}, {I + 1, J}, {I, J - 1}};
				const int32 Ed[4][2][2] = {{{I, J}, {I, J + 1}}, {{I, J + 1}, {I + 1, J + 1}}, {{I + 1, J + 1}, {I + 1, J}}, {{I + 1, J}, {I, J}}};
				for (int32 E = 0; E < 4; ++E)
				{
					const int32 Ni = Nb[E][0];
					if (Ni < 0 || Ni >= NT)
					{
						continue;   // pole: degenerate edge
					}
					const int32 Nj = Wrap(Nb[E][1]);
					if (Reg[Ni * NP + Nj] == K)
					{
						continue;
					}
					const FVector3f A = OuterP(Ed[E][0][0], Ed[E][0][1]), Bv = OuterP(Ed[E][1][0], Ed[E][1][1]);
					if ((A - Bv).SizeSquared() < 1e-6f)
					{
						continue;
					}
					const FVector3f Cn = (Pa + Pb + Pc + Pd) * 0.25f;
					const FVector3f Mid = (A + Bv) * 0.5f;
					const FVector3f Rad = Mid.GetSafeNormal();
					FVector3f Wn = Mid - Cn;
					Wn = (Wn - Rad * FVector3f::DotProduct(Wn, Rad)).GetSafeNormal();
					const float Ta = Thick(Ed[E][0][0], Ed[E][0][1]), Tb = Thick(Ed[E][1][0], Ed[E][1][1]);
					const float Ra = A.Size(), Rb = Bv.Size();
					const FVector3f Ai = A.GetSafeNormal() * (Ra - Ta), Bi = Bv.GetSafeNormal() * (Rb - Tb);
					// rows across the wall at fixed depths so the green skin line / white rind / red flesh bands keep their size, then
					// flesh rows torn by the shared noise (zero at the outer / inner surfaces they weld to, small in the rind)
					auto RowDepth = [](int32 Rw, float T)
					{
						switch (Rw)
						{
						case 0: return 0.0f;
						case 1: return FMath::Min(0.18f, T);
						case 2: return FMath::Min(1.4f, T);
						case 3: return T > 1.4f ? 1.4f + (T - 1.4f) / 3.0f : T;
						case 4: return T > 1.4f ? 1.4f + (T - 1.4f) * 2.0f / 3.0f : T;
						default: return T;
						}
					};
					auto RowPoint = [&](const FVector3f& O, const FVector3f& In, float T, int32 Rw)
					{
						const float Dp = RowDepth(Rw, T);
						const float F = Dp / FMath::Max(T, 1e-3f);
						if (F <= 0.0f) return O;
						if (F >= 0.999f) return In;
						FVector3f P = FMath::Lerp(O, In, F);
						const FVector3f Rd = P.GetSafeNormal();
						// small cells near the grid poles (long axis X) would fold: fade the tear out there
						const float Pole = FMath::Clamp(FMath::Sqrt(FMath::Max(0.0f, 1.0f - Rd.X * Rd.X)) * 2.5f, 0.0f, 1.0f);
						const float K = Opts.TearCm * (Dp <= 1.4f ? 0.25f : 1.0f) * Pole;
						if (K > 0.0f)
						{
							FVector3f V = TearVec(P);
							V -= Rd * FVector3f::DotProduct(V, Rd);
							P += V * K;
						}
						return P;
					};
					// a thin wall has fewer distinct rows: a row that does not go deeper on one side becomes a triangle (no zero-area
					// faces for MATS' cutters); one that goes deeper on neither side is skipped
					int32 Prev[2] = {-1, -1};
					const float Ua = static_cast<float>(Ed[E][0][1]) / NP, Va = static_cast<float>(Ed[E][0][0]) / NT;
					const float Ub = static_cast<float>(Ed[E][1][1]) / NP, Vb = static_cast<float>(Ed[E][1][0]) / NT;
					for (int32 Rw = 0; Rw < 6; ++Rw)
					{
						const bool bNewA = Rw == 0 || RowDepth(Rw, Ta) > RowDepth(Rw - 1, Ta) + 1e-3f;
						const bool bNewB = Rw == 0 || RowDepth(Rw, Tb) > RowDepth(Rw - 1, Tb) + 1e-3f;
						if (!bNewA && !bNewB)
						{
							continue;
						}
						int32 Ia = Prev[0], Ib = Prev[1];
						if (bNewA)
						{
							const FVector3f Pa2 = RowPoint(A, Ai, Ta, Rw);
							Ia = B.Add(Pa2, Wn, FVector2f(Ua, Va), FleshUV(Pa2, Wn), FLinearColor(Pa2.Size() / Ra, 0.4f, 0, 1));
						}
						if (bNewB)
						{
							const FVector3f Pb2 = RowPoint(Bv, Bi, Tb, Rw);
							Ib = B.Add(Pb2, Wn, FVector2f(Ub, Vb), FleshUV(Pb2, Wn), FLinearColor(Pb2.Size() / Rb, 0.4f, 0, 1));
						}
						if (Prev[0] >= 0)
						{
							if (bNewA && bNewB)
							{
								B.Quad(0, Prev[0], Prev[1], Ib, Ia);
							}
							else if (bNewB)
							{
								B.Tri(0, Prev[0], Prev[1], Ib);
							}
							else
							{
								B.Tri(0, Prev[0], Prev[1], Ia);
							}
						}
						Prev[0] = Ia; Prev[1] = Ib;
					}
				}
			}
		}
		if (Cells == 0 || B.NumTris() == 0)
		{
			return;
		}
		// piece frame: Z = mean outward normal, centre = bounds centre in that frame
		FVector3f Nm = FVector3f::ZeroVector, Cn = FVector3f::ZeroVector;
		for (const TPair<int32, int32>& P : OutV)
		{
			Nm += B.V[P.Value].N;
			Cn += B.V[P.Value].P;
		}
		Cn /= FMath::Max(1, OutV.Num());
		const FVector3f Z = Nm.GetSafeNormal().IsNearlyZero() ? Cn.GetSafeNormal() : Nm.GetSafeNormal();
		const FVector3f X = BoomMeshAnyPerp(Z), Y = FVector3f::CrossProduct(Z, X);
		B.Reframe(Cn, X, Y, Z);
		const FBox3f Bx = B.Bounds();
		const FVector3f Mid = Bx.GetCenter();
		for (FBuilder::FVert& Vx : B.V)
		{
			Vx.P -= Mid;
		}
		TSharedPtr<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe> Geo = MakeShared<UE::Geometry::FDynamicMesh3, ESPMode::ThreadSafe>();
		B.ToDynamicMesh(*Geo, true);
		if (Geo->TriangleCount() == 0)
		{
			return;
		}
		// shading normals from the torn geometry (elements stay split at the rim / skin edges: those stay hard)
		UE::Geometry::FMeshNormals::QuickRecomputeOverlayNormals(*Geo);
		FPiece& Pc = Slots[K];
		Pc.HalfCm = (Bx.GetExtent()).ComponentMax(FVector3f(0.4f, 0.4f, 0.4f));
		Pc.CentreLocal = Cn + X * Mid.X + Y * Mid.Y + Z * Mid.Z;
		Pc.RotLocal = FQuat4f(FMatrix44f(X, Y, Z, FVector3f::ZeroVector));
		Pc.Dir = Cn.GetSafeNormal();
		Pc.VolumeCm3 = static_cast<float>(MeshVolumeCm3(*Geo));
		Pc.bClosed = Geo->IsClosed();
		Pc.AvgThickCm = ThSum / FMath::Max(1, Cells);
		Pc.MassKg = FMath::Max(0.01f, Pc.VolumeCm3 * GDensity / 1000.0f);
		Pc.Geo = Geo;
		Ok[K] = 1;
	});
	for (int32 K = 0; K < Slots.Num(); ++K)
	{
		if (Ok[K])
		{
			Out.Add(MoveTemp(Slots[K]));
		}
	}
}

UStaticMesh* BuildFleshChunk(UObject* Outer, UMaterialInterface* Mat, int32 Seed, UE::Geometry::FDynamicMesh3* OutGeo)
{
	// icosphere (2 subdivisions), lumpy, slightly elongated
	TArray<FVector3f> P;
	TArray<FIntVector> F;
	const float T = (1.0f + FMath::Sqrt(5.0f)) * 0.5f;
	const FVector3f Ico[12] = {{-1, T, 0}, {1, T, 0}, {-1, -T, 0}, {1, -T, 0}, {0, -1, T}, {0, 1, T}, {0, -1, -T}, {0, 1, -T}, {T, 0, -1}, {T, 0, 1}, {-T, 0, -1}, {-T, 0, 1}};
	for (const FVector3f& V : Ico) P.Add(V.GetSafeNormal());
	const int32 Fi[20][3] = {{0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
	                         {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1}};
	for (const auto& X : Fi) F.Add(FIntVector(X[0], X[1], X[2]));
	for (int32 It = 0; It < 2; ++It)
	{
		TMap<uint64, int32> Mid;
		auto M = [&](int32 A, int32 B)
		{
			const uint64 K = A < B ? (static_cast<uint64>(A) << 32) | B : (static_cast<uint64>(B) << 32) | A;
			if (const int32* Fd = Mid.Find(K)) return *Fd;
			const int32 I = P.Add(((P[A] + P[B]) * 0.5f).GetSafeNormal());
			Mid.Add(K, I);
			return I;
		};
		TArray<FIntVector> F2;
		for (const FIntVector& Tr : F)
		{
			const int32 A = M(Tr.X, Tr.Y), B = M(Tr.Y, Tr.Z), C = M(Tr.Z, Tr.X);
			F2.Add(FIntVector(Tr.X, A, C)); F2.Add(FIntVector(Tr.Y, B, A)); F2.Add(FIntVector(Tr.Z, C, B)); F2.Add(FIntVector(A, B, C));
		}
		F = MoveTemp(F2);
	}
	const FVector3f Sc(1.0f + 0.35f * Hash01(Seed * 3u), 0.8f + 0.3f * Hash01(Seed * 3u + 1u), 0.7f + 0.3f * Hash01(Seed * 3u + 2u));
	TArray<FVector3f> Q;
	for (const FVector3f& D : P)
	{
		const float R = 1.0f + 0.22f * SNoise(D, Seed, 3.5f, 5) + 0.08f * SNoise(D, Seed + 5, 9.0f, 5);
		Q.Add(D * R * Sc);
	}
	// faceted-ish fracture: per-face normals blended with smooth
	FBuilder B(1);
	for (const FIntVector& Tr : F)
	{
		const FVector3f A = Q[Tr.X], Bq = Q[Tr.Y], C = Q[Tr.Z];
		FVector3f Fn = FVector3f::CrossProduct(Bq - A, C - A).GetSafeNormal();
		if (FVector3f::DotProduct(Fn, A + Bq + C) < 0.0f) Fn = -Fn;
		int32 Id[3];
		const FVector3f* Ps[3] = {&A, &Bq, &C};
		for (int32 K = 0; K < 3; ++K)
		{
			const FVector3f N = (Fn * 0.6f + Ps[K]->GetSafeNormal() * 0.4f).GetSafeNormal();
			const float L = 0.6f + 0.15f * Hash01(Seed * 11u + Tr.X);
			Id[K] = B.Add(*Ps[K], N, FVector2f(Ps[K]->X, Ps[K]->Y) * 0.25f, FleshUV(*Ps[K] * 3.0f, N), FLinearColor(L, 0.7f, 0, 1));
		}
		B.Tri(0, Id[0], Id[1], Id[2]);
	}
	if (OutGeo)
	{
		B.ToDynamicMesh(*OutGeo, true);
	}
	return B.Build(Outer, {Mat});
}

// ─── containers ──────────────────────────────────────────────────────────────────────────────────────────────────────
UStaticMesh* BuildJar(UObject* Outer, UMaterialInterface* Body, UMaterialInterface* Lid, float R, float H, bool bBucket)
{
	FBuilder B(2);
	JarBuilder(B, R, H, bBucket);
	return B.Build(Outer, {Body, Lid});
}

void JarBuilder(FBuilder& B, float R, float H, bool bBucket)
{
	const int32 NP = 40;
	// profile (radius, z) bottom -> top of the body
	TArray<FVector2f> Pr;
	if (bBucket)
	{
		const float Rb = R * 0.88f;
		Pr = {{0.0f, 0.0f}, {Rb - 1.0f, 0.0f}, {Rb, 0.6f}, {FMath::Lerp(Rb, R, 0.5f), H * 0.5f}, {R, H - 2.5f}, {R + 0.6f, H - 2.0f}, {R + 0.6f, H - 1.0f}, {R, H - 0.8f}};
	}
	else
	{
		Pr = {{0.0f, 0.0f}, {R - 0.6f, 0.0f}, {R, 0.6f}, {R, H * 0.45f}, {R, H * 0.82f}, {R * 0.95f, H * 0.88f}, {R * 0.84f, H * 0.9f}};
	}
	const float Top = Pr.Last().Y;
	TArray<int32> Prev;
	for (int32 K = 0; K < Pr.Num(); ++K)
	{
		TArray<int32> Ring;
		for (int32 J = 0; J <= NP; ++J)
		{
			const float A = 2.0f * PI * J / NP;
			const FVector3f D(FMath::Cos(A), FMath::Sin(A), 0.0f);
			const FVector3f P = D * Pr[K].X + FVector3f(0, 0, Pr[K].Y);
			FVector3f N;
			if (K == 0) N = FVector3f(0, 0, -1);
			else
			{
				const FVector2f T = (K + 1 < Pr.Num() ? Pr[K + 1] : Pr[K]) - Pr[K - 1];
				N = (D * T.Y - FVector3f(0, 0, T.X)).GetSafeNormal();
			}
			Ring.Add(B.Add(P, N, FVector2f(static_cast<float>(J) / NP, 1.0f - Pr[K].Y / Top), FVector2f(P.X, P.Y) / 12.0f, FLinearColor(1, 0, 0, 1)));
		}
		if (Prev.Num())
		{
			for (int32 J = 0; J < NP; ++J)
			{
				B.Quad(0, Prev[J], Ring[J], Ring[J + 1], Prev[J + 1]);
			}
		}
		Prev = Ring;
	}
	// lid: a short cylinder with a ribbed edge
	const float Lr = bBucket ? R + 0.9f : R * 0.9f, Lh = bBucket ? 2.2f : 1.8f, Z0 = bBucket ? H - 1.2f : Pr.Last().Y - 0.2f;
	const int32 Ctr = B.Add(FVector3f(0, 0, Z0 + Lh), FVector3f(0, 0, 1), FVector2f(0.5f, 0.5f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1));
	TArray<int32> R0, R1, R2;
	for (int32 J = 0; J <= NP; ++J)
	{
		const float A = 2.0f * PI * J / NP;
		const FVector3f D(FMath::Cos(A), FMath::Sin(A), 0.0f);
		const float Rib = Lr * (1.0f + ((J % 2) ? 0.006f : 0.0f));
		R0.Add(B.Add(D * Rib + FVector3f(0, 0, Z0), D, FVector2f(static_cast<float>(J) / NP, 0.0f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1)));
		R1.Add(B.Add(D * Rib + FVector3f(0, 0, Z0 + Lh), D, FVector2f(static_cast<float>(J) / NP, 0.1f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1)));
		R2.Add(B.Add(D * Rib + FVector3f(0, 0, Z0 + Lh), FVector3f(0, 0, 1), FVector2f(0.5f + D.X * 0.5f, 0.5f + D.Y * 0.5f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1)));
	}
	for (int32 J = 0; J < NP; ++J)
	{
		B.Quad(1, R0[J], R1[J], R1[J + 1], R0[J + 1]);
		B.Tri(1, Ctr, R2[J], R2[J + 1]);
	}
}

UStaticMesh* BuildShard(UObject* Outer, UMaterialInterface* Mat, float Size, float CurveR, float Th, int32 Seed, FVector& OutHalf, UE::Geometry::FDynamicMesh3* OutGeo)
{
	FBuilder B(1);
	const int32 N = 5;
	TArray<int32> Fo, Bk;
	const float Sx = Size * (0.6f + 0.6f * Hash01(Seed)), Sy = Size * (0.5f + 0.5f * Hash01(Seed + 1));
	auto Pt = [&](int32 I, int32 J, float Off)
	{
		float U = (static_cast<float>(I) / (N - 1) - 0.5f), V = (static_cast<float>(J) / (N - 1) - 0.5f);
		// ragged outline: pull the border in by noise
		if (I == 0 || J == 0 || I == N - 1 || J == N - 1)
		{
			const float K = 0.65f + 0.35f * Hash01(Seed * 31u + I * 7u + J);
			U *= K; V *= K;
		}
		const float A = U * Sx / CurveR;
		return FVector3f(FMath::Sin(A) * (CurveR + Off), V * Sy, FMath::Cos(A) * (CurveR + Off) - CurveR);
	};
	for (int32 J = 0; J < N; ++J)
	{
		for (int32 I = 0; I < N; ++I)
		{
			const FVector3f P = Pt(I, J, 0.0f), Pb = Pt(I, J, -Th);
			const FVector3f Nn = (P + FVector3f(0, 0, CurveR)).GetSafeNormal();
			Fo.Add(B.Add(P, Nn, FVector2f(0.5f + P.X / 40.0f, 0.5f + P.Y / 40.0f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1)));
			Bk.Add(B.Add(Pb, -Nn, FVector2f(0.5f + P.X / 40.0f, 0.95f), FVector2f(0, 0), FLinearColor(1, 0, 0, 1)));
		}
	}
	for (int32 J = 0; J + 1 < N; ++J)
	{
		for (int32 I = 0; I + 1 < N; ++I)
		{
			const int32 A = J * N + I;
			B.Quad(0, Fo[A], Fo[A + 1], Fo[A + N + 1], Fo[A + N]);
			B.Quad(0, Bk[A], Bk[A + 1], Bk[A + N + 1], Bk[A + N]);
		}
	}
	// the torn rim between both faces (WAVE 3: closed solid, so the shard can be cut again and has a real volume)
	{
		TArray<int32> Ring;
		for (int32 I = 0; I < N; ++I) Ring.Add(I);                       // J = 0
		for (int32 J = 1; J < N; ++J) Ring.Add(J * N + N - 1);           // I = N-1
		for (int32 I = N - 2; I >= 0; --I) Ring.Add((N - 1) * N + I);   // J = N-1
		for (int32 J = N - 2; J >= 1; --J) Ring.Add(J * N);              // I = 0
		const FVector3f Ctr = B.V[Fo[(N / 2) * N + N / 2]].P;
		for (int32 E = 0; E < Ring.Num(); ++E)
		{
			const int32 A = Ring[E], C = Ring[(E + 1) % Ring.Num()];
			const FBuilder::FVert Fa = B.V[Fo[A]], Fc = B.V[Fo[C]], Ba = B.V[Bk[A]], Bc = B.V[Bk[C]];
			const FVector3f Nm = (Fa.N + Fc.N).GetSafeNormal();
			FVector3f Rn = (Fa.P + Fc.P) * 0.5f - Ctr;
			Rn = (Rn - Nm * FVector3f::DotProduct(Rn, Nm)).GetSafeNormal();
			const int32 Q0 = B.Add(Fa.P, Rn, Fa.UV0, Fa.UV1, Fa.C), Q1 = B.Add(Fc.P, Rn, Fc.UV0, Fc.UV1, Fc.C);
			const int32 Q2 = B.Add(Bc.P, Rn, Bc.UV0, Bc.UV1, Bc.C), Q3 = B.Add(Ba.P, Rn, Ba.UV0, Ba.UV1, Ba.C);
			B.Quad(0, Q0, Q1, Q2, Q3);
		}
	}
	const FBox3f Bx = B.Bounds();
	OutHalf = FVector(Bx.GetExtent()).ComponentMax(FVector(0.3));
	for (FBuilder::FVert& V : B.V) V.P -= Bx.GetCenter();
	if (OutGeo)
	{
		B.ToDynamicMesh(*OutGeo, true);
	}
	return B.Build(Outer, {Mat});
}

UStaticMesh* BuildBoard(UObject* Outer, UMaterialInterface* Mat, const FVector& H, int32 Seed, bool bSplinterTop, bool bCollision, UE::Geometry::FDynamicMesh3* OutGeo)
{
	FBuilder B(1);
	AddBox(B, 0, FVector3f::ZeroVector, FVector3f(H), Seed);
	if (OutGeo)
	{
		B.ToDynamicMesh(*OutGeo, true);
	}
	return B.Build(Outer, {Mat}, bCollision ? H : FVector::ZeroVector, FVector::ZeroVector, bCollision);
}

void StubBuilder(FBuilder& B, float Post, float H, float Spl, int32 Seed)
{
	// a post snapped off by a blast: four sides up to a jagged rim (corners + edge mids at random heights), a splintered
	// top fanned from a raised centre, flat bottom. Pivot = bottom centre, grain along Z (UV0 V in metres).
	const float Hf = Post * 0.5f;
	const FVector2f Rim[8] = {{Hf, Hf}, {0, Hf}, {-Hf, Hf}, {-Hf, 0}, {-Hf, -Hf}, {0, -Hf}, {Hf, -Hf}, {Hf, 0}};
	float Ht[8];
	for (int32 K = 0; K < 8; ++K)
	{
		const float R = Hash01(static_cast<uint32>(Seed) * 13u + K);
		Ht[K] = (K % 2) ? H + Spl * (R - 0.25f) : H - Spl * 0.6f * R;
		Ht[K] = FMath::Max(Ht[K], H * 0.3f);
	}
	const float Uo = Hash01(Seed) * 3.0f;
	auto Uv0 = [Uo](float S, float Z) { return FVector2f((S + Uo) / 100.0f, (Z + Uo * 37.0f) / 100.0f); };
	const FLinearColor C(1, 0, 0, 1);
	// sides: corner k*2 -> mid k*2+1 -> corner k*2+2
	for (int32 Sd = 0; Sd < 4; ++Sd)
	{
		const int32 K0 = Sd * 2, K1 = Sd * 2 + 1, K2 = (Sd * 2 + 2) % 8;
		const FVector2f E = (Rim[K2] - Rim[K0]).GetSafeNormal();
		const FVector3f N(E.Y, -E.X, 0.0f);   // outward (rim runs counter-clockwise seen from +Z)
		const FVector3f On = FVector3f::DotProduct(N, FVector3f(Rim[K1].X, Rim[K1].Y, 0)) < 0.0f ? -N : N;
		auto P3 = [&](int32 K, float Z) { return FVector3f(Rim[K].X, Rim[K].Y, Z); };
		auto S = [&](int32 K) { return FVector2f::DotProduct(Rim[K], E); };
		const int32 B0 = B.Add(P3(K0, 0.0f), On, Uv0(S(K0), 0.0f), FVector2f(Rim[K0]) / 12.0f, C);
		const int32 B2 = B.Add(P3(K2, 0.0f), On, Uv0(S(K2), 0.0f), FVector2f(Rim[K2]) / 12.0f, C);
		const int32 T0 = B.Add(P3(K0, Ht[K0]), On, Uv0(S(K0), Ht[K0]), FVector2f(Rim[K0]) / 12.0f, C);
		const int32 T1 = B.Add(P3(K1, Ht[K1]), On, Uv0(S(K1), Ht[K1]), FVector2f(Rim[K1]) / 12.0f, C);
		const int32 T2 = B.Add(P3(K2, Ht[K2]), On, Uv0(S(K2), Ht[K2]), FVector2f(Rim[K2]) / 12.0f, C);
		B.Tri(0, B0, B2, T2);
		B.Tri(0, B0, T2, T1);
		B.Tri(0, B0, T1, T0);
	}
	// splintered top: fan from a raised centre, faceted (own vertices per triangle)
	const FVector3f Top(0.0f, 0.0f, H + Spl * 0.4f * Hash01(static_cast<uint32>(Seed) * 7u + 5u));
	for (int32 K = 0; K < 8; ++K)
	{
		const int32 K2 = (K + 1) % 8;
		const FVector3f A(Rim[K].X, Rim[K].Y, Ht[K]), Bq(Rim[K2].X, Rim[K2].Y, Ht[K2]);
		FVector3f Fn = FVector3f::CrossProduct(A - Top, Bq - Top).GetSafeNormal();
		if (Fn.Z < 0.0f) Fn = -Fn;
		const int32 I0 = B.Add(Top, Fn, FVector2f(Top.X, Top.Y) / 100.0f, FVector2f(Top.X, Top.Y) / 12.0f, C);
		const int32 I1 = B.Add(A, Fn, FVector2f(A.X, A.Y) / 100.0f, FVector2f(A.X, A.Y) / 12.0f, C);
		const int32 I2 = B.Add(Bq, Fn, FVector2f(Bq.X, Bq.Y) / 100.0f, FVector2f(Bq.X, Bq.Y) / 12.0f, C);
		B.Tri(0, I0, I1, I2);
	}
	// bottom
	const FVector3f Dn(0, 0, -1);
	const int32 Q0 = B.Add(FVector3f(Hf, Hf, 0), Dn, FVector2f(Hf, Hf) / 100.0f, FVector2f(Hf, Hf) / 12.0f, C);
	const int32 Q1 = B.Add(FVector3f(-Hf, Hf, 0), Dn, FVector2f(-Hf, Hf) / 100.0f, FVector2f(-Hf, Hf) / 12.0f, C);
	const int32 Q2 = B.Add(FVector3f(-Hf, -Hf, 0), Dn, FVector2f(-Hf, -Hf) / 100.0f, FVector2f(-Hf, -Hf) / 12.0f, C);
	const int32 Q3 = B.Add(FVector3f(Hf, -Hf, 0), Dn, FVector2f(Hf, -Hf) / 100.0f, FVector2f(Hf, -Hf) / 12.0f, C);
	B.Quad(0, Q0, Q1, Q2, Q3);
}

void AddBox(FBuilder& B, int32 Section, const FVector3f& Centre, const FVector3f& Hf, int32 Seed)
{
	// long axis = Z (grain): UV0 U across, V along (metres)
	const FVector3f Nrm[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
	const float Uo = Hash01(Seed) * 3.0f;
	for (int32 F = 0; F < 6; ++F)
	{
		const FVector3f N = Nrm[F];
		const FVector3f U = FMath::Abs(N.Z) > 0.5f ? FVector3f(1, 0, 0) : FVector3f::CrossProduct(FVector3f(0, 0, 1), N);
		const FVector3f Vv = FVector3f::CrossProduct(N, U);
		const int32 Seg = 1;
		TArray<int32> Row0, Row1;
		for (int32 S = 0; S <= Seg; ++S)
		{
			const float T = static_cast<float>(S) / Seg * 2.0f - 1.0f;
			const FVector3f Pb(N.X * Hf.X, N.Y * Hf.Y, N.Z * Hf.Z);
			const FVector3f Pu = FVector3f(U.X * Hf.X, U.Y * Hf.Y, U.Z * Hf.Z) * T;
			const FVector3f P0 = Pb + Pu - FVector3f(Vv.X * Hf.X, Vv.Y * Hf.Y, Vv.Z * Hf.Z);
			const FVector3f P1 = Pb + Pu + FVector3f(Vv.X * Hf.X, Vv.Y * Hf.Y, Vv.Z * Hf.Z);
			auto Uv = [&](const FVector3f& P) { return FVector2f((FVector3f::DotProduct(P, U.GetAbs()) + Uo) / 100.0f, (P.Z + Uo * 37.0f) / 100.0f); };
			Row0.Add(B.Add(P0 + Centre, N, Uv(P0), FVector2f(P0.X, P0.Y) / 12.0f, FLinearColor(1, 0, 0, 1)));
			Row1.Add(B.Add(P1 + Centre, N, Uv(P1), FVector2f(P1.X, P1.Y) / 12.0f, FLinearColor(1, 0, 0, 1)));
		}
		for (int32 S = 0; S < Seg; ++S)
		{
			B.Quad(Section, Row0[S], Row0[S + 1], Row1[S + 1], Row1[S]);
		}
	}
}

// ─── FDynamicMesh3 output (generators) ───────────────────────────────────────────────────────────────────────────────
void FBuilder::ToDynamicMesh(UE::Geometry::FDynamicMesh3& Out, bool bWeld) const
{
	using namespace UE::Geometry;
	Out = FDynamicMesh3();
	Out.EnableAttributes();
	Out.Attributes()->SetNumUVLayers(3);
	Out.Attributes()->EnablePrimaryColors();
	Out.Attributes()->EnableMaterialID();
	FDynamicMeshNormalOverlay* Nrm = Out.Attributes()->PrimaryNormals();
	FDynamicMeshColorOverlay* Col = Out.Attributes()->PrimaryColors();
	FDynamicMeshUVOverlay* Uv[3] = {Out.Attributes()->GetUVLayer(0), Out.Attributes()->GetUVLayer(1), Out.Attributes()->GetUVLayer(2)};
	FDynamicMeshMaterialAttribute* MatId = Out.Attributes()->GetMaterialID();
	TMap<FIntVector, int32> Weld;
	TArray<int32> Vid;
	Vid.SetNum(V.Num());
	for (int32 I = 0; I < V.Num(); ++I)
	{
		const FVert& X = V[I];
		int32 Id = -1;
		if (bWeld)
		{
			const FIntVector Q(FMath::RoundToInt(X.P.X * 500.0f), FMath::RoundToInt(X.P.Y * 500.0f), FMath::RoundToInt(X.P.Z * 500.0f));
			if (const int32* F = Weld.Find(Q))
			{
				Id = *F;
			}
			else
			{
				Id = Out.AppendVertex(FVector3d(X.P));
				Weld.Add(Q, Id);
			}
		}
		else
		{
			Id = Out.AppendVertex(FVector3d(X.P));
		}
		Vid[I] = Id;
	}
	// overlay elements are created only when a triangle uses them, one per (builder vertex, mesh vertex): no orphan
	// elements (parent -1) and never one element shared by two mesh vertices (WAVE 3: mesh ops cut / cap these meshes)
	struct FEl { int32 N, C, U0, U1, U2; };
	TMap<uint64, FEl> Els;
	auto El = [&](int32 Bi, int32 Mv) -> FEl
	{
		const uint64 K = (static_cast<uint64>(static_cast<uint32>(Bi)) << 32) | static_cast<uint32>(Mv);
		if (const FEl* F = Els.Find(K))
		{
			return *F;
		}
		const FVert& X = V[Bi];
		FEl E;
		E.N = Nrm->AppendElement(X.N);
		E.C = Col->AppendElement(FVector4f(X.C.R, X.C.G, X.C.B, X.C.A));
		E.U0 = Uv[0]->AppendElement(X.UV0);
		E.U1 = Uv[1]->AppendElement(X.UV1);
		E.U2 = Uv[2]->AppendElement(FVector2f(X.C.R, X.C.G));
		Els.Add(K, E);
		return E;
	};
	for (int32 S = 0; S < Sections.Num(); ++S)
	{
		const TArray<int32>& T = Sections[S];
		for (int32 I = 0; I + 2 < T.Num(); I += 3)
		{
			const int32 A = T[I], B = T[I + 1], C = T[I + 2];
			if (Vid[A] == Vid[B] || Vid[B] == Vid[C] || Vid[A] == Vid[C])
			{
				continue;
			}
			FIndex3i Tv(Vid[A], Vid[B], Vid[C]);
			int32 Tid = Out.AppendTriangle(Tv);
			if (Tid < 0)
			{
				// non-manifold edge after welding: give this triangle its own vertices (rare; BuildShells avoids it)
				Tv = FIndex3i(Out.AppendVertex(Out.GetVertex(Vid[A])), Out.AppendVertex(Out.GetVertex(Vid[B])), Out.AppendVertex(Out.GetVertex(Vid[C])));
				Tid = Out.AppendTriangle(Tv);
				if (Tid < 0)
				{
					continue;
				}
			}
			const FEl Ea = El(A, Tv.A), Eb = El(B, Tv.B), Ec = El(C, Tv.C);
			Nrm->SetTriangle(Tid, FIndex3i(Ea.N, Eb.N, Ec.N));
			Col->SetTriangle(Tid, FIndex3i(Ea.C, Eb.C, Ec.C));
			Uv[0]->SetTriangle(Tid, FIndex3i(Ea.U0, Eb.U0, Ec.U0));
			Uv[1]->SetTriangle(Tid, FIndex3i(Ea.U1, Eb.U1, Ec.U1));
			Uv[2]->SetTriangle(Tid, FIndex3i(Ea.U2, Eb.U2, Ec.U2));
			MatId->SetValue(Tid, S);
		}
	}
}

float MelonCentreZ(const FMelonShape& S)
{
	return S.C * 0.965f + 0.05f;
}

void ApplyDents(UE::Geometry::FDynamicMesh3& M, const FVector3f& Centre, const TArray<FDent>& Dents)
{
	using namespace UE::Geometry;
	if (!M.HasAttributes() || Dents.Num() == 0)
	{
		return;
	}
	TArray<float> Scale, Wet, Dark;
	Scale.Init(1.0f, M.MaxVertexID());
	Wet.Init(0.0f, M.MaxVertexID());
	Dark.Init(0.0f, M.MaxVertexID());
	for (int32 Vi : M.VertexIndicesItr())
	{
		const FVector3f P = FVector3f(M.GetVertex(Vi)) - Centre;
		const float R0 = P.Size();
		if (R0 < 0.1f)
		{
			continue;
		}
		const FVector3f D = P / R0;
		const FBoomMeshSurf Sf = DentPoint(R0, D, Dents);
		const float R1 = Sf.P.Size();
		Scale[Vi] = R1 / R0;
		Wet[Vi] = Sf.Wet;
		Dark[Vi] = Sf.Dark;
		M.SetVertex(Vi, FVector3d(Centre + D * R1));
	}
	FDynamicMeshAttributeSet* At = M.Attributes();
	if (At->NumUVLayers() > 2)
	{
		FDynamicMeshUVOverlay* U2 = At->GetUVLayer(2);
		for (int32 E : U2->ElementIndicesItr())
		{
			const int32 Vi = U2->GetParentVertex(E);
			if (!Scale.IsValidIndex(Vi))
			{
				continue;   // element not used by any triangle (degenerate / skipped)
			}
			FVector2f L = U2->GetElement(E);
			L.X = FMath::Min(1.0f, L.X * FMath::Min(1.0f, Scale[Vi]));
			L.Y = FMath::Max(L.Y, Wet[Vi]);
			U2->SetElement(E, L);
		}
	}
	if (FDynamicMeshColorOverlay* Col = At->PrimaryColors())
	{
		for (int32 E : Col->ElementIndicesItr())
		{
			const int32 Vi = Col->GetParentVertex(E);
			if (!Dark.IsValidIndex(Vi))
			{
				continue;
			}
			FVector4f C = Col->GetElement(E);
			C.Z = FMath::Max(C.Z, Dark[Vi]);
			C.Y = FMath::Max(C.Y, Wet[Vi]);
			Col->SetElement(E, C);
		}
	}
	FMeshNormals::QuickRecomputeOverlayNormals(M);
}

void StandBuilder(FBuilder& B, float H, const FVector2f& Top, float TopT, float Post, int32 Seed, TArray<TArray<FVector>>* Hulls)
{
	const FVector3f PostH(Post * 0.5f, Post * 0.5f, H * 0.5f);
	AddBox(B, 0, FVector3f(0, 0, H * 0.5f), PostH, Seed);
	const FVector3f TopH(Top.X * 0.5f, Top.Y * 0.5f, TopT * 0.5f);
	// plank on top: grain along X (box long axis is Z -> build rotated by swapping)
	const int32 First = B.V.Num();
	AddBox(B, 0, FVector3f::ZeroVector, FVector3f(TopH.X, TopH.Z, TopH.Y), Seed + 1);
	for (int32 I = First; I < B.V.Num(); ++I)
	{
		FBuilder::FVert& X = B.V[I];
		X.P = FVector3f(X.P.X, X.P.Z, X.P.Y) + FVector3f(0, 0, H + TopH.Z);
		X.N = FVector3f(X.N.X, X.N.Z, X.N.Y);
	}
	// swapping Y / Z mirrors the triangles: re-orient them from the normals
	for (TArray<int32>& T : B.Sections)
	{
		for (int32 I = 0; I + 2 < T.Num(); I += 3)
		{
			if (T[I] >= First)
			{
				const FVector3f& Pa = B.V[T[I]].P;
				const FVector3f Ng = FVector3f::CrossProduct(B.V[T[I + 2]].P - Pa, B.V[T[I + 1]].P - Pa);
				if (FVector3f::DotProduct(Ng, B.V[T[I]].N + B.V[T[I + 1]].N + B.V[T[I + 2]].N) < 0.0f)
				{
					Swap(T[I + 1], T[I + 2]);
				}
			}
		}
	}
	if (Hulls)
	{
		auto Box = [](const FVector& C, const FVector& Hx)
		{
			TArray<FVector> P;
			for (int32 K = 0; K < 8; ++K)
			{
				P.Add(C + FVector((K & 1) ? Hx.X : -Hx.X, (K & 2) ? Hx.Y : -Hx.Y, (K & 4) ? Hx.Z : -Hx.Z));
			}
			return P;
		};
		Hulls->Add(Box(FVector(0, 0, H * 0.5f), FVector(PostH)));
		Hulls->Add(Box(FVector(0, 0, H + TopH.Z), FVector(TopH)));
	}
}
}
