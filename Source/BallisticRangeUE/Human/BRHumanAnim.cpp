// WAVE 5 MOTION / WAVE 8 BEHAVIOR: see BRHumanAnim.h
#include "Human/BRHumanAnim.h"

#include "Animation/AnimInstanceProxy.h"
#include "Animation/AnimNodeBase.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimationPoseData.h"
#include "AnimationRuntime.h"
#include "BonePose.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CoreMisc.h"   // FSelfRegisteringExec (LEAD fix 18:40: Misc/SelfRegisteringExec.h does not exist in 5.8)
#include "Misc/ScopeLock.h"
#include <atomic>

namespace BRHumanAnimLocal
{
	double GFreezeUntil = 0.0;
	TAutoConsoleVariable<int32> CVarFreeze(TEXT("br.human.MotionFreeze"), 0, TEXT("1: human idle pinned at t=0 and no life offsets / hit reactions' idle drift (deterministic poses for tests)"));
	TAutoConsoleVariable<float> CVarFreezeT(TEXT("br.human.MotionFreezeT"), 3.8f, TEXT("idle time (s) the frozen idle is pinned at (3.8 = the old single-node idle at the time the WOUND grid test runs)"));
	TAutoConsoleVariable<int32> CVarProc(TEXT("br.human.PoseLayer"), 1, TEXT("WAVE 8: 0 disables the procedural pose layer (surrender / cower / look-at / gestures / breathing) for A/B"));
	TAutoConsoleVariable<int32> CVarPoseDebug(TEXT("br.human.PoseDebug"), 0, TEXT("W8: 1 logs the arm IK geometry (component space) about once a second per human"));
	TAutoConsoleVariable<float> CVarPalmSign(TEXT("br.human.PalmSign"), 1.f, TEXT("WAVE 8: -1 flips the detected palm normal (if palms face backwards on a new skeleton)"));
	struct FFreezeExec : public FSelfRegisteringExec
	{
		virtual bool Exec_Runtime(UWorld*, const TCHAR* Cmd, FOutputDevice&) override   // LEAD fix: FExec::Exec is final in 5.8
		{
			if (FCString::Strnicmp(Cmd, TEXT("br.human.WoundTest"), 18) == 0 || FCString::Strnicmp(Cmd, TEXT("br.human.HitGrid"), 16) == 0 ||
			    FCString::Strnicmp(Cmd, TEXT("br.human.Probe"), 14) == 0)
			{
				GFreezeUntil = FPlatformTime::Seconds() + 180.0;
				UE_LOG(LogTemp, Log, TEXT("BRMOTION freeze 180 s (%s)"), Cmd);
			}
			return false;
		}
	};
	FFreezeExec GFreezeExec;

	float Smooth(float X)
	{
		X = FMath::Clamp(X, 0.f, 1.f);
		return X * X * (3.f - 2.f * X);
	}

	// measured natural speed of a locomotion clip on a body (planted-foot speed relative to the root, cm/s; root speed if
	// the clip carries root motion); per mesh because the stride scales with the body's own bone lengths
	struct FSpeedKey
	{
		const void* Clip = nullptr;
		const void* Mesh = nullptr;
		bool operator==(const FSpeedKey& O) const { return Clip == O.Clip && Mesh == O.Mesh; }
	};
	uint32 GetTypeHash(const FSpeedKey& K) { return HashCombine(::GetTypeHash(K.Clip), ::GetTypeHash(K.Mesh)); }
	FCriticalSection GSpeedLock;
	TMap<FSpeedKey, FVector2f> GSpeed;

	float Exp01(float Dt, float Tau) { return Tau <= 1e-4f ? 1.f : 1.f - FMath::Exp(-Dt / Tau); }

	std::atomic<uint64> GEvalCycles{ 0 };
	std::atomic<int32> GEvalCount{ 0 };
	struct FEvalTimer
	{
		uint64 C0 = FPlatformTime::Cycles64();
		~FEvalTimer()
		{
			GEvalCycles.fetch_add(FPlatformTime::Cycles64() - C0, std::memory_order_relaxed);
			GEvalCount.fetch_add(1, std::memory_order_relaxed);
		}
	};
}

void BRHumanAnimEvalStats(double& OutMs, int32& OutCount)
{
	const uint64 C = BRHumanAnimLocal::GEvalCycles.exchange(0);
	OutCount = BRHumanAnimLocal::GEvalCount.exchange(0);
	OutMs = FPlatformTime::ToMilliseconds64(C);
}

bool BRMotionFrozen()
{
	return BRHumanAnimLocal::CVarFreeze.GetValueOnAnyThread() != 0 || FPlatformTime::Seconds() < BRHumanAnimLocal::GFreezeUntil;
}

float UBRHumanAnimInstance::ClipSpeedCms(const UAnimSequence* Clip, const void* MeshKey)
{
	using namespace BRHumanAnimLocal;
	FScopeLock L(&GSpeedLock);
	const FVector2f* V = GSpeed.Find(FSpeedKey{ Clip, MeshKey });
	return V ? FMath::Max(V->X, V->Y) : -1.f;
}

void UBRHumanAnimInstance::SetClipSpeedCms(const UAnimSequence* Clip, const void* MeshKey, float Cms, float RootCms)
{
	using namespace BRHumanAnimLocal;
	FScopeLock L(&GSpeedLock);
	GSpeed.Add(FSpeedKey{ Clip, MeshKey }, FVector2f(Cms, RootCms));
}

// ─── the proxy: base pose + layers + procedural pose (any thread; reads only the snapshot) ─────────────────────────────
class FBRHumanAnimProxy : public FAnimInstanceProxy
{
public:
	FBRHumanAnimProxy() {}
	explicit FBRHumanAnimProxy(UAnimInstance* InInstance) : FAnimInstanceProxy(InInstance) {}

	virtual void PreUpdate(UAnimInstance* InAnimInstance, float DeltaSeconds) override
	{
		FAnimInstanceProxy::PreUpdate(InAnimInstance, DeltaSeconds);
		if (UBRHumanAnimInstance* I = Cast<UBRHumanAnimInstance>(InAnimInstance))
		{
			I->TickLayers(DeltaSeconds, Snap);
		}
	}

	virtual bool Evaluate(FPoseContext& Output) override
	{
		const BRHumanAnimLocal::FEvalTimer Timer;
		UAnimSequence* Idle = Snap.Idle.Get();
		Output.ResetToRefPose();
		if (!Idle)
		{
			return true;
		}
		const FBoneContainer& BC = Output.Pose.GetBoneContainer();
		FAnimationPoseData Out(Output);

		// WAVE 8: one clip speed measurement per frame (startup)
		for (const TWeakObjectPtr<UAnimSequence>& M : Snap.Measure)
		{
			if (UAnimSequence* A = M.Get())
			{
				if (UBRHumanAnimInstance::ClipSpeedCms(A, Snap.MeshKey) < 0.f)
				{
					MeasureClip(A, BC);
					break;
				}
			}
		}

		// 1) base: idle + locomotion (normalised weights, one shared stride phase)
		bool bAny = false;
		float Wacc = 0.f;
		auto AddSample = [&](UAnimSequence* A, float T, float W, bool bLoop)
		{
			if (!A || W <= 0.001f)
			{
				return;
			}
			const FAnimExtractContext Ctx(static_cast<double>(T), false, FDeltaTimeRecord(), bLoop);
			if (!bAny)
			{
				A->GetAnimationPose(Out, Ctx);
				bAny = true;
				Wacc = W;
				return;
			}
			FPoseContext Tmp(this);
			Tmp.ResetToRefPose();
			FAnimationPoseData TmpData(Tmp);
			A->GetAnimationPose(TmpData, Ctx);
			FAnimationRuntime::BlendTwoPosesTogetherInPlace(Out, TmpData, Wacc / (Wacc + W));
			Wacc += W;
		};
		AddSample(Idle, Snap.IdleT, FMath::Max(0.001f, Snap.IdleW), true);
		for (int32 i = 0; i < Snap.NumLoco; ++i)
		{
			AddSample(Snap.Loco[i].Clip.Get(), Snap.Loco[i].T, Snap.Loco[i].W, true);
		}
		if (Snap.NumLoco > 0 && BC.GetNumBones() > 0)
		{
			// in-place playback: the brain moves the actor (a clip's own root motion would drift and snap back)
			const FCompactPoseBoneIndex RootI(0);
			Output.Pose[RootI] = BC.GetRefPoseTransform(RootI);
		}

		// 2) additive hit reactions
		for (int32 i = 0; i < Snap.NumReact; ++i)
		{
			UAnimSequence* Clip = Snap.React[i].Clip.Get();
			const float W = Snap.React[i].W;
			if (!Clip || W <= 0.001f)
			{
				continue;
			}
			FPoseContext Tmp(this);
			Tmp.Pose.ResetToAdditiveIdentity();
			FAnimationPoseData TmpData(Tmp);
			const FAnimExtractContext Ctx(static_cast<double>(FMath::Min(Snap.React[i].T, Clip->GetPlayLength())), false);
			if (Clip->IsValidAdditive())
			{
				Clip->GetAnimationPose(TmpData, Ctx);
				FAnimationRuntime::AccumulateAdditivePose(Out, TmpData, W, Clip->AdditiveAnimType);
			}
			else
			{
				// authored as a plain pose: its motion relative to its own first frame
				FPoseContext Base(this);
				Base.ResetToRefPose();
				FAnimationPoseData BaseData(Base);
				Clip->GetAnimationPose(BaseData, FAnimExtractContext(0.0, false));
				Tmp.ResetToRefPose();
				Clip->GetAnimationPose(TmpData, Ctx);
				FAnimationRuntime::ConvertPoseToAdditive(Tmp.Pose, Base.Pose);
				FAnimationRuntime::AccumulateAdditivePose(Out, TmpData, W, EAdditiveAnimationType::AAT_LocalSpaceBase);
			}
		}

		// 3) death pose layer
		UAnimSequence* Death = Snap.Death.Get();
		if (Death && Snap.DeathW > 0.001f)
		{
			FPoseContext Tmp(this);
			Tmp.ResetToRefPose();
			FAnimationPoseData TmpData(Tmp);
			Death->GetAnimationPose(TmpData, FAnimExtractContext(static_cast<double>(FMath::Min(Snap.DeathT, Death->GetPlayLength())), false));
			// the physics lays the body down: keep the base's root / pelvis transforms
			for (const FName Keep : { FName(TEXT("root")), FName(TEXT("pelvis")) })
			{
				const int32 BoneI = BC.GetPoseBoneIndexForBoneName(Keep);
				if (BoneI != INDEX_NONE)
				{
					const FCompactPoseBoneIndex CI = BC.MakeCompactPoseIndex(FMeshPoseBoneIndex(BoneI));
					if (CI.IsValid())
					{
						Tmp.Pose[CI] = Output.Pose[CI];
					}
				}
			}
			FAnimationRuntime::BlendTwoPosesTogetherInPlace(Out, TmpData, 1.f - FMath::Min(1.f, Snap.DeathW));
		}
		Output.Pose.NormalizeRotations();

		// 4) WAVE 8 procedural pose
		if (BRHumanAnimLocal::CVarPoseDebug.GetValueOnAnyThread() != 0 && (++DbgN % 15) == 1)
		{
			UE_LOG(LogTemp, Log, TEXT("BRPOSE eval: proc %d frozen %d idle %s loco %d/%.2f react %d death %.2f | sur %.2f plead %.2f cower %.2f hold %.2f/%.2f limp %.2f/%.2f bones %d"),
			       Snap.bProc ? 1 : 0, Snap.bFrozen ? 1 : 0, Idle ? *Idle->GetName() : TEXT("-"), Snap.NumLoco, Snap.LocoW, Snap.NumReact, Snap.DeathW, Snap.P.Surrender,
			       Snap.P.Plead, Snap.P.Cower, Snap.P.Hold[0], Snap.P.Hold[1], Snap.P.ArmLimp[0], Snap.P.ArmLimp[1], BC.GetNumBones());
		}
		if (Snap.bProc && !Snap.bFrozen && BRHumanAnimLocal::CVarProc.GetValueOnAnyThread() != 0)
		{
			Procedural(Output);
		}
		return true;
	}

	FBRAnimSnapshot Snap;

private:
	int32 DbgN = 0;
	// compact-pose bone indices (int32, -1 = not in this LOD), re-resolved when the bone container changes
	struct FBones
	{
		uint16 Serial = 0xFFFF;
		int32 NumBones = -1;
		int32 Pelvis = -1, Head = -1;
		int32 Chain[8] = { -1, -1, -1, -1, -1, -1, -1, -1 };   // spine_01..05, neck_01, neck_02, head
		int32 Clav[2] = { -1, -1 }, Upper[2] = { -1, -1 }, Lower[2] = { -1, -1 }, Hand[2] = { -1, -1 };
		int32 Thigh[2] = { -1, -1 }, Calf[2] = { -1, -1 }, Foot[2] = { -1, -1 };
		int32 Mid1[2] = { -1, -1 }, Idx1[2] = { -1, -1 }, Pinky1[2] = { -1, -1 }, Thumb1[2] = { -1, -1 };
		TArray<int32> Fingers[2];
		bool bArms = false, bLegs = false;
	};
	FBones Bn;
	// hand frame (hand-local finger direction + palm normal), from the knuckles: fixed in the hand bone's frame
	FVector FingerL[2] = { FVector::ZeroVector, FVector::ZeroVector }, PalmL[2] = { FVector::ZeroVector, FVector::ZeroVector };
	bool bHandFrame = false;

	int32 Find(const FBoneContainer& BC, const TCHAR* Name) const
	{
		const int32 M = BC.GetPoseBoneIndexForBoneName(FName(Name));
		if (M == INDEX_NONE)
		{
			return -1;
		}
		const FCompactPoseBoneIndex C = BC.MakeCompactPoseIndex(FMeshPoseBoneIndex(M));
		return C.IsValid() ? C.GetInt() : -1;
	}

	void Resolve(const FBoneContainer& BC)
	{
		if (Bn.Serial == BC.GetSerialNumber() && Bn.NumBones == BC.GetNumBones())
		{
			return;
		}
		Bn = FBones();
		Bn.Serial = BC.GetSerialNumber();
		Bn.NumBones = BC.GetNumBones();
		Bn.Pelvis = Find(BC, TEXT("pelvis"));
		Bn.Head = Find(BC, TEXT("head"));
		const TCHAR* ChainN[8] = { TEXT("spine_01"), TEXT("spine_02"), TEXT("spine_03"), TEXT("spine_04"), TEXT("spine_05"), TEXT("neck_01"), TEXT("neck_02"), TEXT("head") };
		for (int32 i = 0; i < 8; ++i) Bn.Chain[i] = Find(BC, ChainN[i]);
		const TCHAR* Sfx[2] = { TEXT("_l"), TEXT("_r") };
		for (int32 s = 0; s < 2; ++s)
		{
			auto F = [&](const TCHAR* Base) { return Find(BC, *(FString(Base) + Sfx[s])); };
			Bn.Clav[s] = F(TEXT("clavicle"));
			Bn.Upper[s] = F(TEXT("upperarm"));
			Bn.Lower[s] = F(TEXT("lowerarm"));
			Bn.Hand[s] = F(TEXT("hand"));
			Bn.Thigh[s] = F(TEXT("thigh"));
			Bn.Calf[s] = F(TEXT("calf"));
			Bn.Foot[s] = F(TEXT("foot"));
			Bn.Mid1[s] = F(TEXT("middle_01"));
			Bn.Idx1[s] = F(TEXT("index_01"));
			Bn.Pinky1[s] = F(TEXT("pinky_01"));
			Bn.Thumb1[s] = F(TEXT("thumb_01"));
			for (const TCHAR* Fg : { TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("thumb") })
			{
				for (const TCHAR* Seg : { TEXT("_01"), TEXT("_02"), TEXT("_03") })
				{
					const int32 I = Find(BC, *(FString(Fg) + Seg + Sfx[s]));
					if (I >= 0) Bn.Fingers[s].Add(I);
				}
			}
		}
		Bn.bArms = Bn.Upper[0] >= 0 && Bn.Lower[0] >= 0 && Bn.Hand[0] >= 0 && Bn.Upper[1] >= 0 && Bn.Lower[1] >= 0 && Bn.Hand[1] >= 0;
		Bn.bLegs = Bn.Pelvis >= 0 && Bn.Thigh[0] >= 0 && Bn.Calf[0] >= 0 && Bn.Foot[0] >= 0 && Bn.Thigh[1] >= 0 && Bn.Calf[1] >= 0 && Bn.Foot[1] >= 0;
		bHandFrame = false;
	}

	void MeasureClip(UAnimSequence* A, const FBoneContainer& BC)
	{
		const int32 FootI[2] = { Find(BC, TEXT("foot_l")), Find(BC, TEXT("foot_r")) };
		const int32 PelvisI = Find(BC, TEXT("pelvis"));
		const float Len = FMath::Max(0.05f, static_cast<float>(A->GetPlayLength()));
		if (FootI[0] < 0 || FootI[1] < 0 || PelvisI < 0)
		{
			UBRHumanAnimInstance::SetClipSpeedCms(A, Snap.MeshKey, 150.f, 0.f);
			return;
		}
		constexpr int32 N = 48;
		TArray<FVector, TInlineAllocator<N + 1>> Fp[2], Pv;
		for (int32 i = 0; i <= N; ++i)
		{
			FPoseContext P(this);
			P.ResetToRefPose();
			FAnimationPoseData D(P);
			A->GetAnimationPose(D, FAnimExtractContext(static_cast<double>(Len * i / N), false, FDeltaTimeRecord(), true));
			FCSPose<FCompactPose> CS;
			CS.InitPose(P.Pose);
			for (int32 s = 0; s < 2; ++s) Fp[s].Add(CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(FootI[s])).GetLocation());
			Pv.Add(CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(PelvisI)).GetLocation());
		}
		const float RootCms = static_cast<float>(FVector::Dist2D(Pv[N], Pv[0])) / Len;
		// stance foot: the longest contiguous run of samples within 1.5 cm of the foot's lowest point; the planted foot moves
		// relative to the root by one step length over it, so speed = net horizontal displacement / time (a path length would
		// also count the low swing of a shuffling foot)
		double Sum = 0.0;
		int32 Cnt = 0, Nf = 0;
		const float Dt = Len / N;
		for (int32 s = 0; s < 2; ++s)
		{
			double MinZ = 1e9;
			for (int32 i = 0; i < N; ++i) MinZ = FMath::Min(MinZ, Fp[s][i].Z);
			int32 BestStart = -1, BestLen = 0;
			for (int32 i = 0; i < N; ++i)
			{
				// runs may wrap around the loop
				int32 L = 0;
				while (L < N && Fp[s][(i + L) % N].Z < MinZ + 1.5) ++L;
				if (L > BestLen) { BestLen = L; BestStart = i; }
			}
			if (BestStart >= 0 && BestLen >= 3 && BestLen < N)
			{
				const FVector& P0 = Fp[s][BestStart];
				const FVector& P1 = Fp[s][(BestStart + BestLen - 1) % N];
				Sum += FVector::Dist2D(P1, P0) / ((BestLen - 1) * Dt);
				Cnt += BestLen;
				++Nf;
			}
		}
		const float Stance = Nf > 0 ? static_cast<float>(Sum / Nf) : 150.f;
		UBRHumanAnimInstance::SetClipSpeedCms(A, Snap.MeshKey, Stance, RootCms > 20.f ? RootCms : 0.f);
		UE_LOG(LogTemp, Log, TEXT("BRMOTION clip speed %s: %.0f cm/s (stance foot, %d samples), root %.0f cm/s, len %.2f s, stride %.0f cm"), *A->GetName(), Stance, Cnt,
		       RootCms, Len, FMath::Max(Stance, RootCms) * Len);
	}

	// ---- procedural helpers (component space) ----
	static FVector HorizNorm(const FVector& V, const FVector& Up, const FVector& Fallback)
	{
		const FVector H = V - Up * FVector::DotProduct(V, Up);
		return H.SizeSquared() > 1e-4 ? H.GetSafeNormal() : Fallback;
	}

	static void TwoBone(FCSPose<FCompactPose>& CS, int32 Ia, int32 Ib, int32 Ic, const FVector& Target, const FVector& PoleDir, float Alpha, const FQuat* EndRot)
	{
		if (Alpha <= 0.001f || Ia < 0 || Ib < 0 || Ic < 0)
		{
			return;
		}
		const FCompactPoseBoneIndex A(Ia), B(Ib), C(Ic);
		FTransform Ta = CS.GetComponentSpaceTransform(A), Tb = CS.GetComponentSpaceTransform(B), Tc = CS.GetComponentSpaceTransform(C);
		const FVector Pa = Ta.GetLocation(), Pb = Tb.GetLocation(), Pc = Tc.GetLocation();
		const double L1 = (Pb - Pa).Size(), L2 = (Pc - Pb).Size();
		const FVector ToT = Target - Pa;
		double D = ToT.Size();
		if (L1 < 1.0 || L2 < 1.0 || D < 1e-3)
		{
			return;
		}
		const FVector Dir = ToT / D;
		D = FMath::Clamp(D, FMath::Abs(L1 - L2) + 0.5, (L1 + L2) * 0.995);
		FVector Perp = PoleDir - Dir * FVector::DotProduct(PoleDir, Dir);
		if (Perp.SizeSquared() < 1e-6)
		{
			Perp = (Pb - Pa) - Dir * FVector::DotProduct(Pb - Pa, Dir);
		}
		Perp = Perp.GetSafeNormal();
		if (Perp.IsNearlyZero())
		{
			return;
		}
		const double CosA = FMath::Clamp((L1 * L1 + D * D - L2 * L2) / (2.0 * L1 * D), -1.0, 1.0);
		const double SinA = FMath::Sqrt(FMath::Max(0.0, 1.0 - CosA * CosA));
		const FVector Elbow = Pa + Dir * (L1 * CosA) + Perp * (L1 * SinA);
		const FVector EndP = Pa + Dir * D;
		const FQuat Qa = FQuat::FindBetweenNormals((Pb - Pa) / L1, (Elbow - Pa).GetSafeNormal());
		const FVector LowerNow = Qa.RotateVector(Pc - Pb);
		const FQuat Qb = FQuat::FindBetweenNormals(LowerNow.GetSafeNormal(), (EndP - Elbow).GetSafeNormal());
		Ta.SetRotation((Qa * Ta.GetRotation()).GetNormalized());
		Tb.SetRotation((Qb * Qa * Tb.GetRotation()).GetNormalized());
		Tb.SetLocation(Elbow);
		Tc.SetRotation(EndRot ? *EndRot : (Qb * Qa * Tc.GetRotation()).GetNormalized());
		Tc.SetLocation(EndP);
		TArray<FBoneTransform, TInlineAllocator<3>> Xs;
		Xs.Add(FBoneTransform(A, Ta));
		Xs.Add(FBoneTransform(B, Tb));
		Xs.Add(FBoneTransform(C, Tc));
		CS.LocalBlendCSBoneTransforms(Xs, FMath::Min(1.f, Alpha));
	}

	static void SetOne(FCSPose<FCompactPose>& CS, int32 I, const FTransform& T, float Alpha)
	{
		if (I < 0 || Alpha <= 0.001f)
		{
			return;
		}
		TArray<FBoneTransform, TInlineAllocator<1>> Xs;
		Xs.Add(FBoneTransform(FCompactPoseBoneIndex(I), T));
		CS.LocalBlendCSBoneTransforms(Xs, FMath::Min(1.f, Alpha));
	}

	struct FArmGoal
	{
		FVector Pos = FVector::ZeroVector, Pole = FVector::ZeroVector, Finger = FVector::ZeroVector, Palm = FVector::ZeroVector;
		float W = 0.f, WRot = 0.f;
		void Add(const FVector& P, const FVector& Po, const FVector& Fi, const FVector& Pa, float Wt, bool bRot = true)
		{
			if (Wt <= 0.001f) return;
			Pos += P * Wt;
			Pole += Po * Wt;
			if (bRot)
			{
				Finger += Fi.GetSafeNormal() * Wt;
				Palm += Pa.GetSafeNormal() * Wt;
				WRot += Wt;
			}
			W += Wt;
		}
	};

	void Procedural(FPoseContext& Output)
	{
		using namespace BRHumanAnimLocal;
		const FBoneContainer& BC = Output.Pose.GetBoneContainer();
		Resolve(BC);
		if (!Bn.bArms || !Bn.bLegs || Bn.Head < 0)
		{
			return;
		}
		const FBRPoseIntent& P = Snap.P;
		FCSPose<FCompactPose> CS;
		CS.InitPose(Output.Pose);
		auto Loc = [&CS](int32 I) { return CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(I)).GetLocation(); };

		// anatomical frame of this mesh (component space): forward = the mesh's facing (the direction the brain turns the
		// person; the idle's hips are rotated ~20 deg against it), up = +Z, right = up x forward (UE: Cross(Up, Fwd) = Right)
		const FVector U(0.0, 0.0, 1.0);
		const FVector F = HorizNorm(Snap.FwdCS, U, FVector(0.0, 1.0, 0.0));
		const FVector R = FVector::CrossProduct(U, F).GetSafeNormal();
		// rotation signs (UE is left-handed: find them instead of assuming them)
		const float SFlex = FVector::DotProduct(FQuat(R, 0.1).RotateVector(U), F) > 0.0 ? 1.f : -1.f;   // + = bends forward
		const float SYaw = FVector::DotProduct(FQuat(U, 0.1).RotateVector(F), R) > 0.0 ? 1.f : -1.f;    // + = turns right
		const float SLat = FVector::DotProduct(FQuat(F, 0.1).RotateVector(U), R) > 0.0 ? 1.f : -1.f;    // + = leans right
		auto Flex = [&](float Deg) { return FQuat(R, FMath::DegreesToRadians(Deg) * SFlex); };
		auto Yaw = [&](float Deg) { return FQuat(U, FMath::DegreesToRadians(Deg) * SYaw); };
		auto Lat = [&](float Deg) { return FQuat(F, FMath::DegreesToRadians(Deg) * SLat); };
		const float T = Snap.Time;
		const float Sd = Snap.Seed * 37.f;
		const float Moving = FMath::Clamp(Snap.LocoW, 0.f, 1.f);
		const float Still = 1.f - Moving;

		// hand frames from the knuckles (fixed in the hand bone's frame)
		if (!bHandFrame)
		{
			bHandFrame = true;
			for (int32 s = 0; s < 2; ++s)
			{
				if (Bn.Mid1[s] < 0 || Bn.Idx1[s] < 0 || Bn.Pinky1[s] < 0)
				{
					bHandFrame = false;
					continue;
				}
				const FTransform H = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Hand[s]));
				const FVector Fl = H.InverseTransformVectorNoScale(Loc(Bn.Mid1[s]) - H.GetLocation()).GetSafeNormal();
				FVector Ac = H.InverseTransformVectorNoScale(Loc(Bn.Idx1[s]) - Loc(Bn.Pinky1[s]));
				Ac = (Ac - Fl * FVector::DotProduct(Ac, Fl)).GetSafeNormal();
				FVector N = FVector::CrossProduct(Fl, Ac).GetSafeNormal();
				if (Bn.Thumb1[s] >= 0)
				{
					// the thumb's carpometacarpal joint sits on the palmar side of the knuckle plane
					const FVector Th = H.InverseTransformVectorNoScale(Loc(Bn.Thumb1[s]) - H.GetLocation());
					if (FVector::DotProduct(Th, N) < 0.0) N = -N;
				}
				FingerL[s] = Fl;
				PalmL[s] = N * CVarPalmSign.GetValueOnAnyThread();
			}
		}

		// ---- 1) pelvis: crouch (cower / duck) + weight shift, feet kept planted by leg IK ----
		const float Crouch = FMath::Max(P.Cower * 0.85f, P.Crouch) * Still;
		const float Shift = FMath::Clamp(P.WeightShift, -1.f, 1.f) * Still * (1.f - P.Freeze * 0.7f);
		const double LegLen = (Loc(Bn.Calf[0]) - Loc(Bn.Thigh[0])).Size() + (Loc(Bn.Foot[0]) - Loc(Bn.Calf[0])).Size();
		if (Crouch > 0.005f || FMath::Abs(Shift) > 0.01f)
		{
			const FTransform Foot0 = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[0]));
			const FTransform Foot1 = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[1]));
			FTransform Pv = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Pelvis));
			// a deep cower is a squat: the hips drop ~40 % of leg length and go back, the pelvis tilts forward
			const FVector Off = -U * (Crouch * 0.40 * LegLen + FMath::Abs(Shift) * 0.8) - F * (Crouch * 0.12 * LegLen) + R * (Shift * 3.5);
			Pv.SetLocation(Pv.GetLocation() + Off);
			Pv.SetRotation((Flex(Crouch * 22.f) * Lat(-Shift * 2.5f) * Pv.GetRotation()).GetNormalized());
			SetOne(CS, Bn.Pelvis, Pv, 1.f);
			for (int32 s = 0; s < 2; ++s)
			{
				const FTransform& Ft = s == 0 ? Foot0 : Foot1;
				const FQuat FtR = Ft.GetRotation();
				const float Sgn = s == 0 ? -1.f : 1.f;
				TwoBone(CS, Bn.Thigh[s], Bn.Calf[s], Bn.Foot[s], Ft.GetLocation(), F + R * (0.25f * Sgn), 1.f, &FtR);
			}
		}

		// ---- 2) spine -> neck -> head: hunch / cower / plead lean, breathing, sway, limp lean, look-at ----
		{
			float SpineFlex = 10.f * P.Hunch + 32.f * P.Cower + 10.f * P.Protect + 7.f * P.Plead - 4.f * P.Surrender + Crouch * 8.f;
			float NeckFlex = 6.f * P.Hunch + 20.f * P.Cower + 8.f * P.Protect + 2.f * P.Plead;
			float HeadFlex = 4.f * P.Hunch + 14.f * P.Cower + 8.f * P.Protect + 4.f * P.Surrender;
			float HeadLat = 6.f * P.Plead * FMath::Sin(Sd);
			float SpineLat = -Shift * 1.5f;
			// breathing (rest 12-18 /min, fear / exertion up to ~40 /min) and slow postural sway (0.1-0.2 Hz, ~0.5 deg);
			// attentive immobility (freezing) holds both
			const float Hold = 1.f - 0.8f * P.Freeze;
			const float BreathAmp = FMath::Lerp(0.8f, 2.6f, P.Breath) * Hold;
			const float Br = FMath::Sin(Snap.BreathPh);
			SpineFlex += BreathAmp * Br * 0.5f;
			SpineLat += 0.6f * Hold * Still * FMath::Sin(T * 2.f * PI / (7.f + 4.f * Snap.Seed) + Sd);
			const float HeadYawLife = 1.5f * Hold * FMath::Sin(T * 2.f * PI / (9.f + 3.f * Snap.Seed) + Sd * 0.7f);
			// pleading: small nods with the speech
			HeadFlex += 3.f * P.Talk * FMath::Sin(Snap.TalkPh * 2.f);
			// limp (antalgic gait): the trunk leans over the painful leg while it carries the weight
			if (P.Limp > 0.01f && Moving > 0.05f && P.LimpSide != 0)
			{
				const int32 Hs = P.LimpSide < 0 ? 0 : 1;
				const bool bStance = Loc(Bn.Foot[Hs]).Z < Loc(Bn.Foot[1 - Hs]).Z;
				SpineLat += (bStance ? 7.f : -2.f) * P.Limp * Moving * static_cast<float>(P.LimpSide);
				SpineFlex += 6.f * P.Limp * Moving;
			}
			// look-at: yaw / pitch of the target relative to the body frame, spread spine_03 -> head (clamped)
			float LookYaw = 0.f, LookPitch = 0.f;
			const FVector HeadP = Loc(Bn.Head);
			if (P.Look > 0.01f && !Snap.LookCS.IsNearlyZero())
			{
				const FVector D = (Snap.LookCS - HeadP).GetSafeNormal();
				LookYaw = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(D, R), FVector::DotProduct(D, F)));
				LookPitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(FVector::DotProduct(D, U), -1.0, 1.0)));
				// behind the body: the head goes to its limit rather than flipping sides every frame
				LookYaw = FMath::Clamp(LookYaw, -80.f, 80.f) * P.Look * (1.f - 0.6f * P.Cower);
				LookPitch = FMath::Clamp(LookPitch, -45.f, 35.f) * P.Look * (1.f - 0.8f * P.Cower);
			}
			if (P.LookAway > 0.01f)
			{
				FVector Td = HorizNorm(Snap.ThreatCS - HeadP, U, F);
				const float ThYaw = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Td, R), FVector::DotProduct(Td, F)));
				LookYaw = FMath::Lerp(LookYaw, -FMath::Sign(ThYaw == 0.f ? 1.f : ThYaw) * 40.f, P.LookAway);
				LookPitch = FMath::Lerp(LookPitch, -20.f, P.LookAway);
			}
			LookYaw += HeadYawLife * Still;
			static const float LookFrac[8] = { 0.f, 0.f, 0.08f, 0.08f, 0.12f, 0.22f, 0.15f, 0.35f };
			static const float SpineFrac[8] = { 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, 0.f, 0.f, 0.f };
			float LookSum = 0.f;
			int32 NSpine = 0, NNeck = 0;
			for (int32 i = 0; i < 8; ++i)
			{
				if (Bn.Chain[i] < 0) continue;
				LookSum += LookFrac[i];
				if (i < 5) ++NSpine; else if (i < 7) ++NNeck;
			}
			TArray<FBoneTransform, TInlineAllocator<8>> Xs;
			FVector PrevOld = FVector::ZeroVector, PrevNew = FVector::ZeroVector;
			FQuat Cum = FQuat::Identity;
			bool bFirst = true;
			for (int32 i = 0; i < 8; ++i)
			{
				if (Bn.Chain[i] < 0) continue;
				const float Lf = LookSum > 0.f ? LookFrac[i] / LookSum : 0.f;
				float Fl = 0.f, La = 0.f;
				if (i < 5) { Fl = SpineFlex * (NSpine ? SpineFrac[i] * 5.f / NSpine : 0.f); La = SpineLat / FMath::Max(1, NSpine); }
				else if (i < 7) { Fl = NeckFlex / FMath::Max(1, NNeck); }
				else { Fl = HeadFlex; La = HeadLat; }
				const FQuat Inc = Yaw(LookYaw * Lf) * Flex(Fl - LookPitch * Lf) * Lat(La);
				FTransform Tb = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Chain[i]));
				const FVector Pold = Tb.GetLocation();
				const FVector Pnew = bFirst ? Pold : PrevNew + Cum.RotateVector(Pold - PrevOld);
				Cum = (Inc * Cum).GetNormalized();
				Tb.SetRotation((Cum * Tb.GetRotation()).GetNormalized());
				Tb.SetLocation(Pnew);
				Xs.Add(FBoneTransform(FCompactPoseBoneIndex(Bn.Chain[i]), Tb));
				PrevOld = Pold;
				PrevNew = Pnew;
				bFirst = false;
			}
			// the chain must be parent-before-child and contiguous: it is (spine_01..head of the UE5 mannequin)
			if (Xs.Num() > 0)
			{
				CS.LocalBlendCSBoneTransforms(Xs, 1.f);
			}
		}

		// ---- 3) clavicles: shoulders up (hands-up, hunch, cower) + the breath ----
		for (int32 s = 0; s < 2; ++s)
		{
			if (Bn.Clav[s] < 0) continue;
			const float Side = s == 0 ? -1.f : 1.f;
			const float Elev = 12.f * P.Surrender * (0.6f + 0.4f * P.HandsHigh) + 8.f * P.Hunch + 6.f * P.Cower + 4.f * P.Protect +
			                   FMath::Lerp(0.5f, 2.f, P.Breath) * (1.f - 0.8f * P.Freeze) * FMath::Sin(Snap.BreathPh);
			if (FMath::Abs(Elev) < 0.05f) continue;
			const float SE = FVector::DotProduct(FQuat(F, 0.1).RotateVector(R * Side), U) > 0.0 ? 1.f : -1.f;
			FTransform Tc = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Clav[s]));
			Tc.SetRotation((FQuat(F, FMath::DegreesToRadians(Elev) * SE) * Tc.GetRotation()).GetNormalized());
			SetOne(CS, Bn.Clav[s], Tc, 1.f);
		}

		// ---- 4) arms: IK goals blended by weight ----
		const FVector HeadP = Loc(Bn.Head);
		const FVector ChestP = Bn.Chain[4] >= 0 ? Loc(Bn.Chain[4]) : HeadP - U * 25.0;
		const FVector PelvisP = Loc(Bn.Pelvis);
		const FVector Td = HorizNorm(Snap.ThreatCS.IsNearlyZero() ? F * 1000.0 : Snap.ThreatCS - ChestP, U, F);
		float OpenHand[2] = { 0.f, 0.f };
		for (int32 s = 0; s < 2; ++s)
		{
			const float Side = s == 0 ? -1.f : 1.f;
			const FVector Sh = Loc(Bn.Upper[s]);
			const double L1 = (Loc(Bn.Lower[s]) - Sh).Size(), L2 = (Loc(Bn.Hand[s]) - Loc(Bn.Lower[s])).Size();
			const double Lt = L1 + L2;
			const FVector Rs = R * Side;
			FArmGoal G;
			// hands up, palms out (the universal surrender signal); elbows bent at about shoulder height: the upper arm
			// abducted ~90 deg, the forearm vertical; HandsHigh raises the elbows above the shoulders
			// a hand pressed on a wound wins over the other poses of that arm
			float HoldK = 0.f;
			if (P.Hold[s] > 0.001f && !P.HoldBone[s].IsNone())
			{
				const int32 Mh = BC.GetPoseBoneIndexForBoneName(P.HoldBone[s]);
				const FCompactPoseBoneIndex Hb = Mh != INDEX_NONE ? BC.MakeCompactPoseIndex(FMeshPoseBoneIndex(Mh)) : FCompactPoseBoneIndex(INDEX_NONE);
				if (Hb.IsValid())
				{
					const FTransform Bt = CS.GetComponentSpaceTransform(Hb);
					const FVector Nw = Bt.TransformVectorNoScale(P.HoldNormal[s]).GetSafeNormal();
					const FVector Tg = Bt.TransformPosition(P.HoldLocal[s]) + Nw * 3.0;
					const float Reach = FMath::Clamp(static_cast<float>((Lt * 1.02 - (Tg - Sh).Size()) / (Lt * 0.12)), 0.f, 1.f);
					HoldK = FMath::Clamp(P.Hold[s] * Reach, 0.f, 1.f);
					G.Add(Tg, Rs - U * 0.6 - F * 0.3, U, Nw.IsNearlyZero() ? F : -Nw, HoldK, true);
				}
			}
			const float Free = 1.f - HoldK;
			// elbows at about shoulder height (upper arm abducted ~90 deg, forearm vertical), hands a little in front of the
			// head, palms toward the gun; HandsHigh lifts the elbows ~20 deg above the shoulders
			if (P.Surrender * Free > 0.001f)
			{
				const FVector Lo = Sh + Rs * (L1 * 0.90) + U * (L2 * 0.86) + F * (L1 * 0.22);
				const FVector Hi = Sh + Rs * (L1 * 0.82) + U * (L1 * 0.34 + L2 * 0.92) + F * (L1 * 0.22);
				G.Add(FMath::Lerp(Lo, Hi, P.HandsHigh), Rs - U * 0.35 - F * 0.1, U + Rs * 0.1, Td, P.Surrender * Free);
			}
			// pleading: hands in front of the chest, palms out / up ("please, wait"), moving with the speech
			if (P.Plead * Free > 0.001f)
			{
				const float Ph = Snap.TalkPh + (s == 0 ? 0.4f : 0.f);
				const FVector Tg = Sh + F * (Lt * 0.58) + Rs * (Lt * 0.06) - U * (Lt * 0.10) +
				                   F * (FMath::Sin(Ph) * 4.0 * P.Talk) + U * (FMath::Sin(Ph * 0.5f + 1.f) * 2.5 * P.Talk);
				G.Add(Tg, Rs * 0.8 - U, U * 0.8 + F * 0.45 - Rs * 0.1, Td * 0.8 + U * 0.45, P.Plead * Free);
			}
			// protect: forearms in front of the face, palms out, elbows down
			if (P.Protect * Free > 0.001f)
			{
				const FVector Tg = HeadP + F * (Lt * 0.30) + U * (Lt * 0.04) + Rs * (Lt * 0.09);
				G.Add(Tg, F * 0.4 + Rs * 0.6 - U, U - Rs * 0.3, Td, P.Protect * Free);
			}
			// cower: hands over the back / top of the head, elbows forward framing the face
			if (P.Cower > 0.001f)
			{
				const FVector Tg = HeadP + U * (Lt * 0.10) - F * (Lt * 0.05) + Rs * (Lt * 0.10);
				G.Add(Tg, F + Rs * 0.5 - U * 0.2, -Rs - F * 0.3, -U * 0.7 - F * 0.5, P.Cower);
			}
			// idle gestures: hands on hips, hands clasped in front, hand to the face, checking the wrist
			const bool bOne = (s == 0) == (P.GestureSide < 0);
			if (P.Gesture[0] > 0.001f)
			{
				const FVector Hip = Loc(Bn.Thigh[s]);
				G.Add(Hip + Rs * (Lt * 0.13) + U * (Lt * 0.22) + F * (Lt * 0.01), Rs - F * 0.6, -U * 0.4 + F * 0.8, -Rs, P.Gesture[0]);
			}
			if (P.Gesture[1] > 0.001f)
			{
				G.Add(PelvisP + F * (Lt * 0.27) + U * (Lt * 0.06) + Rs * (Lt * 0.03), Rs * 0.7 - F * 0.3 - U * 0.5, -Rs * 0.6 + F * 0.4 - U * 0.5, -Rs + U * 0.2,
				      P.Gesture[1]);
			}
			if (P.Gesture[2] > 0.001f && bOne)
			{
				G.Add(HeadP + F * (Lt * 0.13) + Rs * (Lt * 0.07) - U * (Lt * 0.10), Rs * 0.5 - U + F * 0.3, U, -F - Rs * 0.3, P.Gesture[2]);
			}
			if (P.Gesture[3] > 0.001f && bOne)
			{
				G.Add(ChestP + F * (Lt * 0.40) + Rs * (Lt * 0.02) - U * (Lt * 0.10), Rs - U * 0.8, -Rs * 0.7 + F * 0.5, -U, P.Gesture[3]);
			}
			float Alpha = FMath::Min(1.f, G.W);
			FVector Goal = G.W > 0.f ? G.Pos / G.W : FVector::ZeroVector;
			FVector Pole = G.W > 0.f ? G.Pole / G.W : -F;
			// an arm that cannot be used hangs at the side
			if (P.ArmLimp[s] > 0.001f)
			{
				const FVector Hang = Sh - U * (Lt * 0.93) + F * (Lt * 0.04) + Rs * (Lt * 0.07);
				Goal = G.W > 0.f ? FMath::Lerp(Goal, Hang, P.ArmLimp[s]) : Hang;
				Pole = FMath::Lerp(Pole, -F + Rs * 0.3, P.ArmLimp[s]);
				Alpha = FMath::Max(Alpha, P.ArmLimp[s]);
			}
			if (Alpha <= 0.001f)
			{
				continue;
			}
			// fear tremor rides on the goal (8-12 Hz physiological tremor, enhanced by adrenaline)
			if (P.Tremble > 0.01f)
			{
				const float A = 0.35f * P.Tremble;
				Goal += FVector(FMath::Sin(T * 61.f + Sd + s), FMath::Sin(T * 73.f + Sd * 1.3f + s * 2.f), FMath::Sin(T * 67.f + Sd * 0.7f)) * A;
			}
			const FVector HandBefore = Loc(Bn.Hand[s]);
			TwoBone(CS, Bn.Upper[s], Bn.Lower[s], Bn.Hand[s], Goal, Pole.GetSafeNormal(), Alpha, nullptr);
			if (CVarPoseDebug.GetValueOnAnyThread() != 0 && (DbgN % 15) == 1)
			{
				UE_LOG(LogTemp, Log, TEXT("BRPOSE arm %d: F %s R %s | shoulder %s L1 %.1f L2 %.1f | goal %s (rel %s) pole %s alpha %.2f | hand before %s after %s elbow %s | sur %.2f hi %.2f plead %.2f cower %.2f"),
				       s, *F.ToCompactString(), *R.ToCompactString(), *Sh.ToCompactString(), L1, L2, *Goal.ToCompactString(), *(Goal - Sh).ToCompactString(),
				       *Pole.GetSafeNormal().ToCompactString(), Alpha, *HandBefore.ToCompactString(), *Loc(Bn.Hand[s]).ToCompactString(), *Loc(Bn.Lower[s]).ToCompactString(),
				       P.Surrender, P.HandsHigh, P.Plead, P.Cower);
			}
			// palm / finger direction
			const float RotW = G.W > 0.f ? Alpha * (G.WRot / G.W) * (1.f - P.ArmLimp[s]) : 0.f;
			if (bHandFrame && RotW > 0.001f && !FingerL[s].IsNearlyZero())
			{
				FTransform Th = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Hand[s]));
				const FVector Fd = G.Finger.GetSafeNormal();
				const FVector Nd = G.Palm.GetSafeNormal();
				if (!Fd.IsNearlyZero() && !Nd.IsNearlyZero())
				{
					const FQuat Rh = Th.GetRotation();
					const FQuat Q1 = FQuat::FindBetweenNormals(Rh.RotateVector(FingerL[s]).GetSafeNormal(), Fd);
					const FVector N1 = Q1.RotateVector(Rh.RotateVector(PalmL[s]));
					const FVector N1p = (N1 - Fd * FVector::DotProduct(N1, Fd)).GetSafeNormal();
					const FVector Ndp = (Nd - Fd * FVector::DotProduct(Nd, Fd)).GetSafeNormal();
					const FQuat Q2 = (N1p.IsNearlyZero() || Ndp.IsNearlyZero()) ? FQuat::Identity : FQuat::FindBetweenNormals(N1p, Ndp);
					Th.SetRotation((Q2 * Q1 * Rh).GetNormalized());
					SetOne(CS, Bn.Hand[s], Th, RotW);
				}
			}
			OpenHand[s] = FMath::Clamp(P.Surrender + 0.8f * P.Plead + 0.7f * P.Protect, 0.f, 1.f) * (1.f - P.ArmLimp[s]);
		}

		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(CS), Output.Pose);

		// ---- 5) local edits: open hands (fingers toward the straight reference pose), tremor on hands / head ----
		for (int32 s = 0; s < 2; ++s)
		{
			if (OpenHand[s] > 0.01f)
			{
				for (const int32 Fi : Bn.Fingers[s])
				{
					const FCompactPoseBoneIndex C(Fi);
					FTransform& L = Output.Pose[C];
					L.SetRotation(FQuat::Slerp(L.GetRotation(), BC.GetRefPoseTransform(C).GetRotation(), 0.75f * OpenHand[s]).GetNormalized());
				}
			}
		}
		if (P.Tremble > 0.01f)
		{
			const float A = FMath::DegreesToRadians(1.4f) * P.Tremble;
			auto Shake = [&](int32 I, float Amp, float Ph)
			{
				if (I < 0) return;
				FTransform& L = Output.Pose[FCompactPoseBoneIndex(I)];
				const FQuat N(FVector(FMath::Sin(T * 59.f + Ph), FMath::Sin(T * 71.f + Ph * 1.7f), FMath::Sin(T * 83.f + Ph * 0.6f)).GetSafeNormal(),
				              Amp * FMath::Sin(T * 64.f + Ph * 2.1f));
				L.SetRotation((L.GetRotation() * N).GetNormalized());
			};
			for (int32 s = 0; s < 2; ++s)
			{
				Shake(Bn.Hand[s], A, Sd + s * 1.3f);
				Shake(Bn.Lower[s], A * 0.4f, Sd + 2.f + s);
			}
			Shake(Bn.Head, A * 0.35f, Sd + 5.f);
			if (Bn.Chain[2] >= 0) Shake(Bn.Chain[2], A * 0.15f * P.Tremble, Sd + 7.f);   // whole-body shiver at extreme fear
		}
	}
};

float UBRHumanAnimInstance::FReactLayer::Weight() const
{
	using namespace BRHumanAnimLocal;
	const float In = InS > 0.f ? Smooth(T / InS) : 1.f;
	const float OutLen = Len * OutFrac;
	const float Out = OutLen > 0.f ? 1.f - Smooth((T - (Len - OutLen)) / OutLen) : 1.f;
	return Amp * In * Out;
}

FAnimInstanceProxy* UBRHumanAnimInstance::CreateAnimInstanceProxy()
{
	return new FBRHumanAnimProxy(this);
}

void UBRHumanAnimInstance::DestroyAnimInstanceProxy(FAnimInstanceProxy* InProxy)
{
	delete InProxy;
}

void UBRHumanAnimInstance::SetIdle(UAnimSequence* Clip, float StartTime, float Rate)
{
	IdleClip = Clip;
	IdleClipRef = Clip;
	IdleT = StartTime;
	IdleRate = Rate;
}

void UBRHumanAnimInstance::PlayReact(UAnimSequence* Clip, float Amp, float Rate, float BlendInS, float BlendOutFrac)
{
	if (!Clip)
	{
		return;
	}
	if (NumReact >= FBRAnimSnapshot::kMaxReact)
	{
		// drop the oldest
		for (int32 i = 1; i < NumReact; ++i) Reacts[i - 1] = Reacts[i];
		--NumReact;
	}
	ReactClipRefs.AddUnique(Clip);
	FReactLayer& L = Reacts[NumReact++];
	L.Clip = Clip;
	L.T = 0.f;
	L.Rate = FMath::Max(0.1f, Rate);
	L.Amp = Amp;
	L.InS = BlendInS;
	L.OutFrac = BlendOutFrac;
	L.Len = Clip->GetPlayLength();
}

void UBRHumanAnimInstance::SetDeath(UAnimSequence* Clip, float Weight, float BlendS, float Rate, float StartFrac)
{
	if (DeathClip.Get() != Clip)
	{
		DeathClip = Clip;
		DeathClipRef = Clip;
		DeathT = Clip ? Clip->GetPlayLength() * FMath::Clamp(StartFrac, 0.f, 1.f) : 0.f;
		DeathW = 0.f;
	}
	DeathRate = Rate;
	SetDeathWeight(Weight, BlendS);
}

void UBRHumanAnimInstance::SetDeathWeight(float Weight, float BlendS)
{
	DeathWTarget = Weight;
	DeathWRate = BlendS > 0.001f ? 1.f / BlendS : 1000.f;
}

void UBRHumanAnimInstance::SetLocoClips(const TArray<UAnimSequence*>& Walk8, const TArray<UAnimSequence*>& Jog8, float WalkMs, float JogMs, float WalkMaxMs, float JogFullMs)
{
	WalkClips.Reset();
	JogClips.Reset();
	for (UAnimSequence* A : Walk8) WalkClips.Add(A);
	for (UAnimSequence* A : Jog8) JogClips.Add(A);
	WalkMsData = WalkMs;
	JogMsData = JogMs;
	WalkMaxMsData = FMath::Max(0.3f, WalkMaxMs);
	JogFullMsData = FMath::Max(WalkMaxMsData + 0.2f, JogFullMs);
}

void UBRHumanAnimInstance::SetLocomotion(float SpeedMs, float DirDeg, float YawRateDegS)
{
	SpeedIn = FMath::Max(0.f, SpeedMs);
	DirIn = DirDeg;
	YawRateIn = YawRateDegS;
}

void UBRHumanAnimInstance::SetIntent(const FBRPoseIntent& Intent, float RaiseS, float LowerS)
{
	IntentIn = Intent;
	RaiseTau = FMath::Max(0.02f, RaiseS);
	LowerTau = FMath::Max(0.02f, LowerS);
	bHasIntent = true;
}

void UBRHumanAnimInstance::SetPersonal(float Seed01)
{
	Seed = FMath::Frac(Seed01);
	BreathPh = Seed * 6.283f;
	TalkPh = Seed * 3.1f;
}

float UBRHumanAnimInstance::ClipCms(const UAnimSequence* A, bool bJog) const
{
	const float Data = bJog ? JogMsData : WalkMsData;
	if (Data > 0.f)
	{
		return Data * 100.f;
	}
	const USkeletalMeshComponent* C = GetSkelMeshComponent();
	const float M = A ? ClipSpeedCms(A, C ? C->GetSkeletalMeshAsset() : nullptr) : -1.f;
	return M > 10.f ? M : (bJog ? 350.f : 150.f);
}

void UBRHumanAnimInstance::TickLoco(float Dt, FBRAnimSnapshot& Out)
{
	using namespace BRHumanAnimLocal;
	Out.NumLoco = 0;
	Out.LocoW = 0.f;
	Out.Measure.Reset();
	const USkeletalMeshComponent* C = GetSkelMeshComponent();
	Out.MeshKey = C ? C->GetSkeletalMeshAsset() : nullptr;
	if (WalkClips.Num() < 8 || BRMotionFrozen())
	{
		SpeedS = 0.f;
		return;
	}
	for (int32 i = 0; i < 8; ++i)
	{
		for (UAnimSequence* A : { WalkClips[i].Get(), JogClips.IsValidIndex(i) ? JogClips[i].Get() : nullptr })
		{
			if (A && ClipSpeedCms(A, Out.MeshKey) < 0.f) Out.Measure.Add(A);
		}
	}
	SpeedS += (SpeedIn - SpeedS) * Exp01(Dt, 0.12f);
	if (SpeedIn > 0.05f)
	{
		const FVector2D Want(FMath::Cos(FMath::DegreesToRadians(DirIn)), FMath::Sin(FMath::DegreesToRadians(DirIn)));
		DirS = FMath::Lerp(DirS, Want, FMath::Clamp(Dt * 8.f, 0.f, 1.f)).GetSafeNormal();
		if (DirS.IsNearlyZero()) DirS = Want;
	}
	TurnS += (FMath::Clamp(YawRateIn / 120.f, -1.f, 1.f) - TurnS) * Exp01(Dt, 0.15f);
	const float S = SpeedS;
	float WWalk = 1.f, WJog = 0.f;
	if (S > WalkMaxMsData && JogClips.Num() >= 8)
	{
		WJog = FMath::Clamp((S - WalkMaxMsData) / (JogFullMsData - WalkMaxMsData), 0.f, 1.f);
		WWalk = 1.f - WJog;
	}
	const float Moving = FMath::Clamp(S / 0.35f, 0.f, 1.f);         // below 0.35 m/s the idle blends in
	const float TurnW = FMath::Abs(TurnS) * (1.f - Moving);          // stepping in place while turning
	float Ang = FMath::RadiansToDegrees(FMath::Atan2(DirS.Y, DirS.X));
	if (Ang < 0.f) Ang += 360.f;
	const int32 D0 = FMath::FloorToInt(Ang / 45.f) % 8, D1 = (D0 + 1) % 8;
	const float F1 = FMath::Frac(Ang / 45.f), F0 = 1.f - F1;
	auto Len = [](const UAnimSequence* A) { return A ? FMath::Max(0.1f, static_cast<float>(A->GetPlayLength())) : 1.f; };
	UAnimSequence* W0 = WalkClips[D0].Get();
	UAnimSequence* W1 = WalkClips[D1].Get();
	UAnimSequence* J0 = JogClips.IsValidIndex(D0) ? JogClips[D0].Get() : nullptr;
	UAnimSequence* J1 = JogClips.IsValidIndex(D1) ? JogClips[D1].Get() : nullptr;
	// stride (cm per cycle) of the blend: each clip's natural speed x its length, so the phase advances by the distance
	// really travelled = speed-matched play rate (no foot sliding)
	const float WalkCycle = F0 * ClipCms(W0, false) * Len(W0) + F1 * ClipCms(W1, false) * Len(W1);
	const float JogCycle = J0 ? F0 * ClipCms(J0, true) * Len(J0) + F1 * ClipCms(J1, true) * Len(J1) : WalkCycle;
	const float Cycle = FMath::Max(20.f, FMath::Lerp(WalkCycle, JogCycle, WJog));
	float DPhase = Dt * S * 100.f / Cycle;
	// turning in place: the feet step on a ~18 cm radius
	UAnimSequence* TurnClip = WalkClips[TurnS >= 0.f ? 2 : 6].Get();
	if (TurnW > 0.01f && TurnClip)
	{
		const float TurnCycle = FMath::Max(20.f, ClipCms(TurnClip, false) * Len(TurnClip));
		DPhase = FMath::Max(DPhase, Dt * FMath::Abs(YawRateIn) * (PI / 180.f) * 18.f / TurnCycle);
	}
	Phase = FMath::Frac(Phase + DPhase);
	const float LocoW = FMath::Max(Moving, TurnW);
	struct FS { UAnimSequence* A; float W; };
	FS Raw[6] = { { W0, WWalk * F0 * Moving }, { W1, WWalk * F1 * Moving }, { J0, WJog * F0 * Moving }, { J1, WJog * F1 * Moving },
	              { TurnClip, TurnW }, { nullptr, 0.f } };
	float Sum = 0.f;
	for (const FS& X : Raw) if (X.A) Sum += X.W;
	for (const FS& X : Raw)
	{
		if (!X.A || X.W <= 0.001f || Sum <= 0.f || Out.NumLoco >= FBRAnimSnapshot::kMaxLoco) continue;
		FBRAnimSnapshot::FLoco& L = Out.Loco[Out.NumLoco++];
		L.Clip = X.A;
		L.T = Phase * Len(X.A);
		L.W = X.W / Sum * LocoW;
	}
	Out.LocoW = LocoW;
}

void UBRHumanAnimInstance::TickPose(float Dt, FBRAnimSnapshot& Out)
{
	using namespace BRHumanAnimLocal;
	const bool bFrozen = BRMotionFrozen();
	Out.bFrozen = bFrozen;
	Out.FwdCS = FwdCSIn;
	Out.bProc = bHasIntent && !bFrozen;
	if (!bHasIntent || bFrozen)
	{
		IntentS = FBRPoseIntent();
		Out.P = IntentS;
		return;
	}
	auto Sm = [&](float& X, float Tg)
	{
		X += (Tg - X) * Exp01(Dt, Tg > X ? RaiseTau : LowerTau);
	};
	FBRPoseIntent& S = IntentS;
	const FBRPoseIntent& I = IntentIn;
	Sm(S.Surrender, I.Surrender); Sm(S.HandsHigh, I.HandsHigh); Sm(S.Plead, I.Plead); Sm(S.Protect, I.Protect); Sm(S.Cower, I.Cower);
	Sm(S.Crouch, I.Crouch); Sm(S.Hunch, I.Hunch); Sm(S.Freeze, I.Freeze); Sm(S.Tremble, I.Tremble); Sm(S.Breath, I.Breath);
	Sm(S.Talk, I.Talk); Sm(S.Look, I.Look); Sm(S.LookAway, I.LookAway); Sm(S.Limp, I.Limp);
	for (int32 g = 0; g < 4; ++g) Sm(S.Gesture[g], I.Gesture[g]);
	S.GestureSide = I.GestureSide;
	// weight shifts are slow (2-3 s), not a raise / lower
	S.WeightShift += (I.WeightShift - S.WeightShift) * Exp01(Dt, 1.2f);
	for (int32 s = 0; s < 2; ++s)
	{
		if (I.HoldBone[s] != S.HoldBone[s] && S.Hold[s] > 0.05f)
		{
			Sm(S.Hold[s], 0.f);   // move off the old wound first
		}
		else
		{
			S.HoldBone[s] = I.HoldBone[s];
			S.HoldLocal[s] = I.HoldLocal[s];
			S.HoldNormal[s] = I.HoldNormal[s];
			Sm(S.Hold[s], I.Hold[s]);
		}
		Sm(S.ArmLimp[s], I.ArmLimp[s]);
	}
	S.LimpSide = I.LimpSide;
	S.ThreatWorld = I.ThreatWorld;
	if (!I.LookWorld.IsNearlyZero())
	{
		LookS = LookS.IsNearlyZero() ? I.LookWorld : LookS + (I.LookWorld - LookS) * Exp01(Dt, 0.2f);   // the head follows the eyes with a ~0.2 s lag (FACE drives the eyes)
	}
	S.LookWorld = LookS;
	LifeT += Dt;
	BreathPh = FMath::Fmod(BreathPh + Dt * 2.f * PI * FMath::Lerp(0.25f, 0.65f, S.Breath), 2.f * PI * 100.f);
	TalkPh = FMath::Fmod(TalkPh + Dt * 2.f * PI * 2.1f * FMath::Max(0.2f, S.Talk), 2.f * PI * 100.f);
	const USkeletalMeshComponent* C = GetSkelMeshComponent();
	const FTransform Cx = C ? C->GetComponentTransform() : FTransform::Identity;
	Out.P = S;
	Out.LookCS = LookS.IsNearlyZero() ? FVector::ZeroVector : Cx.InverseTransformPosition(LookS);
	Out.ThreatCS = I.ThreatWorld.IsNearlyZero() ? FVector::ZeroVector : Cx.InverseTransformPosition(I.ThreatWorld);
	Out.Time = LifeT;
	Out.BreathPh = BreathPh;
	Out.TalkPh = TalkPh;
	Out.Seed = Seed;
}

void UBRHumanAnimInstance::TickLayers(float Dt, FBRAnimSnapshot& Out)
{
	if (UAnimSequence* I = IdleClip.Get())
	{
		const float Len = FMath::Max(0.1f, I->GetPlayLength());
		IdleT = BRMotionFrozen() ? FMath::Min(BRHumanAnimLocal::CVarFreezeT.GetValueOnGameThread(), Len) : FMath::Fmod(IdleT + Dt * IdleRate, Len);
		if (IdleT < 0.f) IdleT += Len;
	}
	Out.Idle = IdleClip;
	Out.IdleT = IdleT;
	TickLoco(Dt, Out);
	Out.IdleW = 1.f - Out.LocoW;
	TickPose(Dt, Out);
	int32 W = 0;
	for (int32 i = 0; i < NumReact; ++i)
	{
		FReactLayer& L = Reacts[i];
		L.T += Dt * L.Rate;
		if (L.T >= L.Len || !L.Clip.IsValid())
		{
			continue;
		}
		Reacts[W++] = L;
	}
	NumReact = W;
	Out.NumReact = NumReact;
	for (int32 i = 0; i < NumReact; ++i)
	{
		Out.React[i].Clip = Reacts[i].Clip;
		Out.React[i].T = Reacts[i].T;
		Out.React[i].W = Reacts[i].Weight();
	}
	if (DeathClip.IsValid())
	{
		DeathT += Dt * DeathRate;
		DeathW = FMath::FInterpConstantTo(DeathW, DeathWTarget, Dt, DeathWRate);
	}
	Out.Death = DeathClip;
	Out.DeathT = DeathT;
	Out.DeathW = DeathW;
}
