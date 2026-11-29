// W4 WOUND: anatomy hit map (see BRWoundAnatomy.h).
#include "Human/BRWoundAnatomy.h"

#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkinnedAsset.h"
#include "PhysicsEngine/BodyInstance.h"

namespace BRWoundAnatomyLocal
{
	bool RayEllipsoid(const FVector& O, const FVector& D, const FVector& C, const FVector& Semi, double& T0, double& T1)
	{
		const FVector S(FMath::Max(0.01, Semi.X), FMath::Max(0.01, Semi.Y), FMath::Max(0.01, Semi.Z));
		const FVector Oc = (O - C) / S;
		const FVector Dd = D / S;
		const double A = Dd.SizeSquared();
		if (A < 1e-12)
		{
			return false;
		}
		const double B = 2.0 * FVector::DotProduct(Oc, Dd);
		const double Cc = Oc.SizeSquared() - 1.0;
		const double Disc = B * B - 4.0 * A * Cc;
		if (Disc <= 0.0)
		{
			return false;
		}
		const double Sq = FMath::Sqrt(Disc);
		T0 = (-B - Sq) / (2.0 * A);
		T1 = (-B + Sq) / (2.0 * A);
		return true;
	}

	void SphereHit(const FVector& O, const FVector& D, const FVector& C, double R, double& Tmin, double& Tmax)
	{
		const FVector Oc = O - C;
		const double A = D.SizeSquared();
		const double B = 2.0 * FVector::DotProduct(Oc, D);
		const double Cc = Oc.SizeSquared() - R * R;
		const double Disc = B * B - 4.0 * A * Cc;
		if (A < 1e-12 || Disc <= 0.0)
		{
			return;
		}
		const double Sq = FMath::Sqrt(Disc);
		Tmin = FMath::Min(Tmin, (-B - Sq) / (2.0 * A));
		Tmax = FMath::Max(Tmax, (-B + Sq) / (2.0 * A));
	}

	/** Capsule = union of two spheres and the clipped cylinder (convex: one interval). */
	bool RayCapsule(const FVector& O, const FVector& D, const FVector& A, const FVector& B, double R, double& T0, double& T1)
	{
		double Tmin = TNumericLimits<double>::Max(), Tmax = -TNumericLimits<double>::Max();
		SphereHit(O, D, A, R, Tmin, Tmax);
		SphereHit(O, D, B, R, Tmin, Tmax);
		const FVector Ba = B - A;
		const double Baba = Ba.SizeSquared();
		if (Baba > 1e-9)
		{
			const FVector Oa = O - A;
			const double P0 = FVector::DotProduct(Oa, Ba) / Baba;
			const double Pd = FVector::DotProduct(D, Ba) / Baba;
			const FVector Dp = D - Ba * Pd;
			const FVector Op = Oa - Ba * P0;
			const double Qa = Dp.SizeSquared();
			const double Qb = 2.0 * FVector::DotProduct(Op, Dp);
			const double Qc = Op.SizeSquared() - R * R;
			double C0 = 0, C1 = 0;
			bool bCyl = false;
			if (Qa > 1e-12)
			{
				const double Disc = Qb * Qb - 4.0 * Qa * Qc;
				if (Disc > 0.0)
				{
					const double Sq = FMath::Sqrt(Disc);
					C0 = (-Qb - Sq) / (2.0 * Qa);
					C1 = (-Qb + Sq) / (2.0 * Qa);
					bCyl = true;
				}
			}
			else if (Qc < 0.0)
			{
				C0 = -1e12;
				C1 = 1e12;
				bCyl = true;
			}
			if (bCyl)
			{
				double S0, S1;
				if (FMath::Abs(Pd) < 1e-12)
				{
					if (P0 < 0.0 || P0 > 1.0)
					{
						bCyl = false;
					}
					S0 = -1e12;
					S1 = 1e12;
				}
				else
				{
					S0 = (0.0 - P0) / Pd;
					S1 = (1.0 - P0) / Pd;
					if (S0 > S1)
					{
						Swap(S0, S1);
					}
				}
				const double I0 = FMath::Max(C0, S0), I1 = FMath::Min(C1, S1);
				if (bCyl && I0 < I1)
				{
					Tmin = FMath::Min(Tmin, I0);
					Tmax = FMath::Max(Tmax, I1);
				}
			}
		}
		if (Tmin < Tmax)
		{
			T0 = Tmin;
			T1 = Tmax;
			return true;
		}
		return false;
	}

	float Frac(float X) { return X - FMath::FloorToFloat(X); }
}

void FBRAnatomyModel::Build(const FBRAnatomyDef& Def, const USkeletalMeshComponent* Body, float HeightCm, int32 DataVersion, FName Variant)
{
	Prims.Reset();
	PrimXf.Reset();
	XfBoneIndex.Reset();
	XfRef.Reset();
	XfWorld.Reset();
	XfBodyBone.Reset();
	XfRelToBody.Reset();
	FirstPrim.Reset();
	Skipped = 0;
	Version = -1;
	const USkinnedAsset* Asset = Body ? Body->GetSkinnedAsset() : nullptr;
	if (!Asset)
	{
		return;
	}
	const FReferenceSkeleton& RS = Asset->GetRefSkeleton();
	Scale = HeightCm > 50.f ? HeightCm / FMath::Max(50.f, Def.RefHeightCm) : 1.f;
	const FBRAnatomyDef::FVariantAdjust* Adj = Def.VariantAdjust.Find(Variant);
	if (!Adj)
	{
		Adj = Def.VariantAdjust.Find(TEXT("default"));
	}
	auto RefPos = [&RS](FName Bone, FVector& Out) -> bool
	{
		const int32 Bi = RS.FindBoneIndex(Bone);
		if (Bi == INDEX_NONE)
		{
			return false;
		}
		Out = FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Bi).GetLocation();
		return true;
	};
	// limb-alignment rotation + segment scale per bone: the reference segment (bone -> child joint) turned onto this
	// skeleton's segment (an A-pose angle or a splayed thigh moves the bones / vessels with the limb)
	struct FAlign
	{
		FQuat R = FQuat::Identity;
		float S = 1.f;
	};
	TMap<FName, FAlign> AlignOf;
	auto Align = [&](FName Bone) -> FAlign
	{
		if (const FAlign* F = AlignOf.Find(Bone))
		{
			return *F;
		}
		FAlign Al;
		Al.S = Scale;
		const FName* Child = Def.BoneChildren.Find(Bone);
		const FVector* D0 = Def.RefBones.Find(Bone);
		const FVector* D1 = Child ? Def.RefBones.Find(*Child) : nullptr;
		FVector V0, V1;
		if (D0 && D1 && RefPos(Bone, V0) && RefPos(*Child, V1))
		{
			const FVector Ud = *D1 - *D0, Uv = V1 - V0;
			if (Ud.SizeSquared() > 1.0 && Uv.SizeSquared() > 1.0)
			{
				Al.R = FQuat::FindBetweenNormals(Ud.GetSafeNormal(), Uv.GetSafeNormal());
				if (Def.LengthScaled.Contains(Bone))
				{
					Al.S = static_cast<float>(Uv.Size() / Ud.Size());
				}
			}
		}
		AlignOf.Add(Bone, Al);
		return Al;
	};
	TMap<int32, int32> XfOf;
	Prims.Reserve(Def.Prims.Num());
	for (const FBRAnatPrim& P0 : Def.Prims)
	{
		const int32 Bi = RS.FindBoneIndex(P0.Bone);
		if (Bi == INDEX_NONE)
		{
			++Skipped;
			continue;
		}
		int32 X = INDEX_NONE;
		if (const int32* Found = XfOf.Find(Bi))
		{
			X = *Found;
		}
		else
		{
			X = XfBoneIndex.Add(Bi);
			XfOf.Add(Bi, X);
			XfRef.Add(FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Bi));
			XfWorld.Add(FTransform::Identity);
			int32 Bb = Bi;
			while (Bb != INDEX_NONE && !const_cast<USkeletalMeshComponent*>(Body)->GetBodyInstance(RS.GetBoneName(Bb)))
			{
				Bb = RS.GetParentIndex(Bb);
			}
			XfBodyBone.Add(Bb);
			XfRelToBody.Add(Bb != INDEX_NONE ? XfRef.Last().GetRelativeTransform(FAnimationRuntime::GetComponentSpaceTransformRefPose(RS, Bb)) : FTransform::Identity);
		}
		// placement frame: the prim's own bone, or one rigid frame for a whole segment (torso: the pelvis) so a rig's own
		// spine-bone curve does not distort the trunk; the prim still MOVES with its own bone (PrimXf) when posed
		const FName* MapBone = Def.SegmentMapBone.Find(P0.Segment);
		FVector RefVar = XfRef[X].GetLocation();
		FName PlaceBone = P0.Bone;
		if (MapBone && !MapBone->IsNone() && RefPos(*MapBone, RefVar))
		{
			PlaceBone = *MapBone;
		}
		const FVector* RefDef = Def.RefBones.Find(PlaceBone);
		const FVector Base = RefDef ? *RefDef : RefVar;
		const FAlign Al = PlaceBone == P0.Bone ? Align(P0.Bone) : FAlign{FQuat::Identity, Scale};
		FVector Off = FVector::ZeroVector;
		float HeadS = 1.f;
		if (Adj)
		{
			if (P0.Segment == FName(TEXT("torso")))
			{
				Off = Adj->TorsoCm;
			}
			else if (P0.Bone == FName(TEXT("head")))
			{
				Off = Adj->HeadCm;
				HeadS = Adj->HeadScale;
			}
		}
		const FQuat R = Al.R;
		const float S = Al.S * HeadS;
		auto Map = [&RefVar, &Base, &R, S, &Off](const FVector& Pt) { return RefVar + R.RotateVector((Pt - Base) * S) + Off; };
		FBRAnatPrim P = P0;
		P.C = Map(P0.C);
		P.A = Map(P0.A);
		P.B = Map(P0.B);
		P.Semi = P0.Semi * S;
		P.Radius = P0.Radius * S;
		P.WallCm = P0.WallCm * S;
		P.Rot = R;
		for (FVector4& Pl : P.Clips)
		{
			// plane n.p + d >= 0 in reference coordinates -> n'.q + (s (n.Base + d) - n'.(RefVar + Off)) >= 0 here, n' = R n
			const FVector N(Pl.X, Pl.Y, Pl.Z);
			const FVector Nr = R.RotateVector(N);
			Pl = FVector4(Nr.X, Nr.Y, Nr.Z, S * (FVector::DotProduct(N, Base) + Pl.W) - FVector::DotProduct(Nr, RefVar + Off));
		}
		const int32 Idx = Prims.Add(P);
		PrimXf.Add(X);
		if (!FirstPrim.Contains(P.Id))
		{
			FirstPrim.Add(P.Id, Idx);
		}
	}
	Version = DataVersion;
}

void FBRAnatomyModel::UpdatePose(const USkeletalMeshComponent* Body)
{
	if (!Body)
	{
		return;
	}
	PoseFromBodies = PoseFromBones = 0;
	const USkinnedAsset* Asset = Body->GetSkinnedAsset();
	for (int32 X = 0; X < XfBoneIndex.Num(); ++X)
	{
		// the hull bullets hit is the physics bodies: place the anatomy on them (bodies sit at their bone frames), so a
		// simulated / lagging / unevaluated bone pose can never separate the organs from the body that was hit
		const FBodyInstance* BI = nullptr;
		if (Asset && XfBodyBone.IsValidIndex(X) && XfBodyBone[X] != INDEX_NONE)
		{
			BI = const_cast<USkeletalMeshComponent*>(Body)->GetBodyInstance(Asset->GetRefSkeleton().GetBoneName(XfBodyBone[X]));
		}
		if (BI && BI->IsValidBodyInstance())
		{
			FTransform Bw = BI->GetUnrealWorldTransform();
			Bw.SetScale3D(FVector::OneVector);
			XfWorld[X] = XfRelToBody[X] * Bw;
			++PoseFromBodies;
		}
		else
		{
			XfWorld[X] = Body->GetBoneTransform(XfBoneIndex[X]);
			++PoseFromBones;
		}
	}
}

FVector FBRAnatomyModel::ToRef(int32 Prim, const FVector& World) const
{
	const int32 X = PrimXf[Prim];
	return XfRef[X].TransformPosition(XfWorld[X].InverseTransformPosition(World));
}

FVector FBRAnatomyModel::PrimWorldCenter(int32 Prim) const
{
	const FBRAnatPrim& P = Prims[Prim];
	const int32 X = PrimXf[Prim];
	const FVector C = P.Shape == EBRPrimShape::Ellipsoid ? P.C : (P.A + P.B) * 0.5;
	return XfWorld[X].TransformPosition(XfRef[X].InverseTransformPosition(C));
}

void FBRAnatomyModel::Query(const FVector& O, const FVector& Dir, float LenCm, TArray<FBRAnatInterval>& Out) const
{
	TArray<FVector, TInlineAllocator<64>> Ox, Dx;
	Ox.SetNum(XfBoneIndex.Num());
	Dx.SetNum(XfBoneIndex.Num());
	for (int32 X = 0; X < XfBoneIndex.Num(); ++X)
	{
		// direction keeps its world length: t stays in world cm
		Ox[X] = XfRef[X].TransformPosition(XfWorld[X].InverseTransformPosition(O));
		Dx[X] = XfRef[X].TransformVector(XfWorld[X].InverseTransformVector(Dir));
	}
	const double L = LenCm;
	for (int32 I = 0; I < Prims.Num(); ++I)
	{
		const FBRAnatPrim& P = Prims[I];
		const FVector& Ro = Ox[PrimXf[I]];
		const FVector& Rd = Dx[PrimXf[I]];
		double T0 = 0, T1 = 0;
		// ellipsoids test in their own axes (identity unless the limb was re-aligned onto this skeleton)
		const bool bRot = P.Shape == EBRPrimShape::Ellipsoid && !P.Rot.Equals(FQuat::Identity, 1e-5f);
		const FVector Eo = bRot ? P.C + P.Rot.UnrotateVector(Ro - P.C) : Ro;
		const FVector Ed = bRot ? P.Rot.UnrotateVector(Rd) : Rd;
		const bool bHit = P.Shape == EBRPrimShape::Ellipsoid ? BRWoundAnatomyLocal::RayEllipsoid(Eo, Ed, P.C, P.Semi, T0, T1)
		                                                   : BRWoundAnatomyLocal::RayCapsule(Ro, Rd, P.A, P.B, P.Radius, T0, T1);
		if (!bHit || T1 <= 0.0 || T0 >= L)
		{
			continue;
		}
		// coverage bands (ribs vs intercostal spaces, hand / foot bones vs soft tissue): deterministic in reference space
		bool bCovered = true;
		if (P.Coverage < 0.999f)
		{
			const FVector Pm = Ro + Rd * FMath::Clamp(T0, 0.0, L);   // (reference-pose position for the bands)
			const float Q = static_cast<float>(Pm.Z + 0.37 * Pm.X + 0.61 * Pm.Y) / P.CoveragePitchCm + 0.17f * (I % 7);
			bCovered = BRWoundAnatomyLocal::Frac(Q) < P.Coverage;
		}
		auto Push = [&](double A, double B, FName Tissue, FName Structure, int32 Pri, bool bWall, int32 PrimIdx)
		{
			A = FMath::Max(A, 0.0);
			B = FMath::Min(B, L);
			if (B - A <= 1e-4)
			{
				return;
			}
			if (P.Clips.Num() > 0)
			{
				const FVector Pm = Ro + Rd * (0.5 * (A + B));
				for (const FVector4& Pl : P.Clips)
				{
					if (Pl.X * Pm.X + Pl.Y * Pm.Y + Pl.Z * Pm.Z + Pl.W < 0.0)
					{
						return;
					}
				}
			}
			FBRAnatInterval& Iv = Out.AddDefaulted_GetRef();
			Iv.Prim = PrimIdx;
			Iv.Structure = Structure;
			Iv.Tissue = Tissue;
			Iv.Segment = P.Segment;
			Iv.T0 = static_cast<float>(A);
			Iv.T1 = static_cast<float>(B);
			Iv.Priority = Pri;
			Iv.bWall = bWall;
		};
		const bool bRib = P.BoneClass == FName(TEXT("rib"));
		if (P.WallCm <= 0.f)
		{
			if (bCovered)
			{
				Push(T0, T1, P.Tissue, P.Id, P.Priority, false, I);
			}
			continue;
		}
		double I0 = 0, I1 = 0;
		bool bInner = false;
		if (P.Shape == EBRPrimShape::Ellipsoid)
		{
			const FVector In(FMath::Max(0.05, P.Semi.X - P.WallCm), FMath::Max(0.05, P.Semi.Y - P.WallCm), FMath::Max(0.05, P.Semi.Z - P.WallCm));
			bInner = BRWoundAnatomyLocal::RayEllipsoid(Eo, Ed, P.C, In, I0, I1);
		}
		else
		{
			bInner = P.Radius > P.WallCm + 0.02f && BRWoundAnatomyLocal::RayCapsule(Ro, Rd, P.A, P.B, P.Radius - P.WallCm, I0, I1);
		}
		const FName GapId = bRib ? FName(TEXT("intercostal")) : FName(*(P.Id.ToString() + TEXT("_soft")));
		auto Wall = [&](double A, double B)
		{
			if (bCovered)
			{
				Push(A, B, P.WallTissue, P.Id, P.Priority, true, I);
			}
			else if (bRib)
			{
				Push(A, B, TEXT("muscle"), GapId, P.Priority, false, INDEX_NONE);
			}
		};
		if (!bInner)
		{
			Wall(T0, T1);
			continue;
		}
		Wall(T0, I0);
		Wall(I1, T1);
		if (!P.HollowInner.IsNone())
		{
			Push(I0, I1, P.HollowInner, P.HollowInner, P.HollowPriority, false, INDEX_NONE);
		}
		else if (bCovered)
		{
			Push(I0, I1, P.Tissue, P.Id, P.Priority, false, I);
		}
	}
}

float FBRAnatomyModel::Gap(int32 Prim, const FVector& O, const FVector& Dir, float LenCm, float& OutT) const
{
	const FBRAnatPrim& P = Prims[Prim];
	const FVector Ro = ToRef(Prim, O);
	const int32 X = PrimXf[Prim];
	const FVector Rd = XfRef[X].TransformVector(XfWorld[X].InverseTransformVector(Dir));
	const double DL = FMath::Max(1e-6, Rd.Size());
	const FVector E = Ro + Rd * LenCm;
	if (P.Shape == EBRPrimShape::Capsule)
	{
		FVector P1, P2;
		FMath::SegmentDistToSegmentSafe(Ro, E, P.A, P.B, P1, P2);
		OutT = static_cast<float>(FVector::Dist(Ro, P1) / DL);
		return static_cast<float>(FVector::Dist(P1, P2)) - P.Radius;
	}
	const FVector S(FMath::Max(0.01, P.Semi.X), FMath::Max(0.01, P.Semi.Y), FMath::Max(0.01, P.Semi.Z));
	const FVector Oc = P.Rot.UnrotateVector(Ro - P.C) / S;
	const FVector Dd = P.Rot.UnrotateVector(Rd) / S;
	const double A = FMath::Max(1e-12, Dd.SizeSquared());
	const double T = FMath::Clamp(-FVector::DotProduct(Oc, Dd) / A, 0.0, static_cast<double>(LenCm));
	OutT = static_cast<float>(T);
	const FVector Pt = Ro + Rd * T;
	const double Dist = FVector::Dist(Pt, P.C);
	const double Norm = (P.Rot.UnrotateVector(Pt - P.C) / S).Size();
	if (Norm < 1e-6)
	{
		return -static_cast<float>(FMath::Min3(S.X, S.Y, S.Z));
	}
	return static_cast<float>(Dist * (1.0 - 1.0 / Norm));
}
