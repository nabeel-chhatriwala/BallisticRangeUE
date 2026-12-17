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
#include "Animation/Skeleton.h"
#include "ReferenceSkeleton.h"
#include "Human/BRBodyPhysConfig.h"   // W11 MOTION: anim.meshRetarget

#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/CoreMisc.h"   // FSelfRegisteringExec (LEAD fix 18:40: Misc/SelfRegisteringExec.h does not exist in 5.8)
#include "Misc/ScopeLock.h"
#include <atomic>

namespace BRHumanAnimLocal
{
	double GFreezeUntil = 0.0;
	TAutoConsoleVariable<int32> CVarLocoDbg(TEXT("br.human.LocoDebug"), 0, TEXT("W12 MOTION test: 1 = the MotionProbe DebugState lists each locomotion clip, its time and weight"));
	TAutoConsoleVariable<int32> CVarFreeze(TEXT("br.human.MotionFreeze"), 0, TEXT("1: human idle pinned at t=0 and no life offsets / hit reactions' idle drift (deterministic poses for tests)"));
	TAutoConsoleVariable<float> CVarFreezeT(TEXT("br.human.MotionFreezeT"), 3.8f, TEXT("idle time (s) the frozen idle is pinned at (3.8 = the old single-node idle at the time the WOUND grid test runs)"));
	TAutoConsoleVariable<int32> CVarProc(TEXT("br.human.PoseLayer"), 1, TEXT("WAVE 8: 0 disables the procedural pose layer (surrender / cower / look-at / gestures / breathing) for A/B"));
	TAutoConsoleVariable<int32> CVarPoseDebug(TEXT("br.human.PoseDebug"), 0, TEXT("W8: 1 logs the arm IK geometry (component space) about once a second per human"));
	TAutoConsoleVariable<float> CVarPalmSign(TEXT("br.human.PalmSign"), 1.f, TEXT("WAVE 8: -1 flips the detected palm normal (if palms face backwards on a new skeleton)"));
	// W11 MOTION: retarget fix (rollback: reactions.json anim.meshRetarget false, or this cvar 0)
	TAutoConsoleVariable<int32> CVarMeshFix(TEXT("br.human.MeshRetarget"), -1,
		TEXT("W11 MOTION: per-mesh retarget correction of the clips (-1 = reactions.json anim.meshRetarget, 0 off = every body bent toward SK_BRHuman's m01 reference pose, 1 on)"));
	TAutoConsoleVariable<int32> CVarW11(TEXT("br.human.W11Motion"), -1,
		TEXT("W11 MOTION A/B: -1 = each fix from reactions.json (w11.*), 0 = every W11 MOTION anim fix off (pre-W11 behaviour), 1 = all on"));
	bool W11On(bool bData)
	{
		const int32 V = CVarW11.GetValueOnAnyThread();
		return V < 0 ? bData : V != 0;
	}
	TAutoConsoleVariable<int32> CVarMeshFixLog(TEXT("br.human.MeshRetargetLog"), 0, TEXT("W11 MOTION: 1 logs the per-bone correction angles of each mesh once (BRMOTION meshfix lines)"));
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
	TMap<FSpeedKey, int32> GSteps;   // W11 MOTION: steps (foot contacts) per loop of a locomotion clip
	TMap<FSpeedKey, float> GPlant;   // W11 MOTION: normalized phase of the left foot's mid-stance (directional clips' phase alignment)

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

bool BRW11Motion(bool bData)
{
	return BRHumanAnimLocal::W11On(bData);
}

bool UBRHumanAnimInstance::SpeedTauFast()
{
	return BRBodyPhysCfg().SpeedTauS < 0.11f;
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

static int32 BRClipSteps(const UAnimSequence* Clip, const void* MeshKey)
{
	using namespace BRHumanAnimLocal;
	FScopeLock L(&GSpeedLock);
	const int32* N = GSteps.Find(FSpeedKey{ Clip, MeshKey });
	return N ? *N : 0;
}

static void BRSetClipSteps(const UAnimSequence* Clip, const void* MeshKey, int32 Steps, float PlantPh)
{
	using namespace BRHumanAnimLocal;
	FScopeLock L(&GSpeedLock);
	GSteps.Add(FSpeedKey{ Clip, MeshKey }, Steps);
	GPlant.Add(FSpeedKey{ Clip, MeshKey }, PlantPh);
}

static float BRClipPlant(const UAnimSequence* Clip, const void* MeshKey)
{
	using namespace BRHumanAnimLocal;
	FScopeLock L(&GSpeedLock);
	const float* P = GPlant.Find(FSpeedKey{ Clip, MeshKey });
	return P ? *P : -1.f;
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
		const bool bRootInPlace = Snap.NumLoco > 0 && BC.GetNumBones() > 0;   // W11 MOTION: applied after the mesh fix (step 3b)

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
		// 3b) W11 MOTION: every clip above reached this mesh through SK_BRHuman's reference pose (m01's): move the pose onto
		// this mesh's own reference pose (same component-space motion per bone, the body keeps its own spine / neck shape)
		if (Snap.bMeshFix)
		{
			ResolveMeshFix(BC, Idle);
			if (Mf.bAny)
			{
				ApplyMeshFix(Output.Pose);
			}
		}
		if (bRootInPlace)
		{
			// in-place playback: the brain moves the actor (a clip's own root motion would drift and snap back)
			const FCompactPoseBoneIndex RootI(0);
			Output.Pose[RootI] = BC.GetRefPoseTransform(RootI);
		}
		Output.Pose.NormalizeRotations();

		// 3c) W11 MOTION: stride warping (natural cadence, see TickLoco)
		if (Snap.StrideW > 0.01f && FMath::Abs(Snap.StrideScale - 1.f) > 0.02f)
		{
			StrideWarp(Output);
		}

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

	// W11 MOTION: rate-limited look-at (degrees, proxy state)
	float LookYawS = 0.f, LookPitchS = 0.f, LookT = -1.f;
	FVector ElbowSide[2] = { FVector::ZeroVector, FVector::ZeroVector };   // W12 MOTION: arm IK elbow side (component space), rate-limited
	float ElbowSideT[2] = { -1.f, -1.f };
	FVector KneeSide[2] = { FVector::ZeroVector, FVector::ZeroVector };   // W12 MOTION: stride IK knee side, rate-limited
	float KneeSideT[2] = { -1.f, -1.f };

	// ---- W11 MOTION: per-mesh retarget correction ----
	// UE's compatible-skeleton remap (Engine SkeletonRemapping.cpp) maps the mannequin clips onto the TARGET SKELETON's
	// reference pose: every body then gets SK_BRHuman's (= m01's) component-space bone orientations, so a body whose own
	// reference spine / neck curves differently is bent toward m01's shape (W9 NECK: m02 neck 17-20 deg, f01h/f03h/f02
	// spine_05 15-20 deg). The exact per-bone fix (same derivation as the engine's remap, solved for the mesh's reference
	// pose instead of the skeleton's): with C_b = S_b^-1 * M_b (S / M = skeleton / mesh reference rotation in component
	// space), L'_b = C_parent^-1 * L_b * C_b gives every bone the same component-space rotation FROM ITS OWN REST POSE that
	// m01's bone gets from its rest pose. m01 / m01h: C = identity (no change).
	struct FMeshFix
	{
		uint16 Serial = 0xFFFF;
		int32 NumBones = -1;
		const void* SrcSkel = nullptr;
		TArray<FQuat> C;
		TArray<int32> Parent;
		TArray<uint8> Drive;   // the clips drive this bone (its name exists in the clips' skeleton)
		bool bAny = false;
	};
	FMeshFix Mf;

	static float QuatDeg(const FQuat& Q)
	{
		return FMath::RadiansToDegrees(2.f * FMath::Acos(FMath::Min(1.f, static_cast<float>(FMath::Abs(Q.W)))));
	}

	void ResolveMeshFix(const FBoneContainer& BC, const UAnimSequence* Clip)
	{
		const USkeleton* Src = Clip ? Clip->GetSkeleton() : nullptr;
		if (Mf.Serial == BC.GetSerialNumber() && Mf.NumBones == BC.GetCompactPoseNumBones() && Mf.SrcSkel == Src)
		{
			return;
		}
		Mf = FMeshFix();
		Mf.Serial = BC.GetSerialNumber();
		Mf.NumBones = BC.GetCompactPoseNumBones();
		Mf.SrcSkel = Src;
		const USkeleton* Skel = BC.GetSkeletonAsset();
		if (!Skel)
		{
			return;
		}
		const FReferenceSkeleton& SR = Skel->GetReferenceSkeleton();
		const TArray<FTransform>& SL = SR.GetRefBonePose();
		TArray<FQuat> SCs;
		SCs.SetNumUninitialized(SL.Num());
		for (int32 i = 0; i < SL.Num(); ++i)
		{
			const int32 Pa = SR.GetParentIndex(i);
			SCs[i] = (Pa >= 0 ? SCs[Pa] * SL[i].GetRotation() : SL[i].GetRotation()).GetNormalized();
		}
		const FReferenceSkeleton* SrcRef = Src ? &Src->GetReferenceSkeleton() : nullptr;
		const int32 N = Mf.NumBones;
		TArray<FQuat> MCs;
		MCs.SetNumUninitialized(N);
		Mf.C.Init(FQuat::Identity, N);
		Mf.Parent.Init(-1, N);
		Mf.Drive.Init(0, N);
		FString Big;
		for (int32 i = 0; i < N; ++i)
		{
			const FCompactPoseBoneIndex I(i);
			const FCompactPoseBoneIndex Pa = BC.GetParentBoneIndex(I);
			Mf.Parent[i] = Pa.IsValid() ? Pa.GetInt() : -1;
			const FQuat L = BC.GetRefPoseTransform(I).GetRotation();
			MCs[i] = (Mf.Parent[i] >= 0 ? MCs[Mf.Parent[i]] * L : L).GetNormalized();
			const FSkeletonPoseBoneIndex S = BC.GetSkeletonPoseIndexFromCompactPoseIndex(I);
			if (!S.IsValid() || !SCs.IsValidIndex(S.GetInt()))
			{
				continue;
			}
			Mf.C[i] = (SCs[S.GetInt()].Inverse() * MCs[i]).GetNormalized();
			const FName Nm = SR.GetBoneName(S.GetInt());
			Mf.Drive[i] = (!SrcRef || SrcRef->FindBoneIndex(Nm) != INDEX_NONE) ? 1 : 0;
			const float Deg = QuatDeg(Mf.C[i]);
			if (Mf.Drive[i] && Deg > 0.05f)
			{
				Mf.bAny = true;
				if (Deg > 3.f && Big.Len() < 600) Big += FString::Printf(TEXT(" %s %.1f"), *Nm.ToString(), Deg);
			}
		}
		if (BRHumanAnimLocal::CVarMeshFixLog.GetValueOnAnyThread() != 0)
		{
			UE_LOG(LogTemp, Log, TEXT("BRMOTION meshfix %s: %d bones, correction %s;%s"), BC.GetSkeletalMeshAsset() ? *BC.GetSkeletalMeshAsset()->GetName() : TEXT("?"), N,
			       Mf.bAny ? TEXT("on") : TEXT("none (mesh = skeleton reference)"), *Big);
		}
	}

	// W11 MOTION: the feet's offsets from the pelvis along the direction of motion are scaled by StrideScale (two-bone leg IK,
	// knee kept on the clip's own knee side, foot orientation kept): shorter steps at a natural cadence, the planted foot
	// still moves with the ground
	void StrideWarp(FPoseContext& Output)
	{
		const FBoneContainer& BC = Output.Pose.GetBoneContainer();
		Resolve(BC);
		if (!Bn.bLegs)
		{
			return;
		}
		FCSPose<FCompactPose> CS;
		CS.InitPose(Output.Pose);
		const FVector U(0.0, 0.0, 1.0);
		const FVector F = HorizNorm(Snap.FwdCS, U, FVector(0.0, 1.0, 0.0));
		const FVector R = FVector::CrossProduct(U, F).GetSafeNormal();
		const float Rad = FMath::DegreesToRadians(Snap.MoveDirDeg);
		const FVector D = (F * FMath::Cos(Rad) + R * FMath::Sin(Rad)).GetSafeNormal();
		const float K = FMath::Lerp(1.f, Snap.StrideScale, FMath::Clamp(Snap.StrideW, 0.f, 1.f)) - 1.f;
		const FVector Pv = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Pelvis)).GetLocation();
		for (int32 s = 0; s < 2; ++s)
		{
			const FTransform Ft = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[s]));
			const FVector P = Ft.GetLocation();
			const FVector Tg = P + D * (FVector::DotProduct(P - Pv, D) * K);
			const FQuat Fr = Ft.GetRotation();
			const FVector Hip = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Thigh[s])).GetLocation();
			const FVector Knee = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Calf[s])).GetLocation();
			FVector KPole = KneePole(Hip, Knee, P, F);
			// W12 MOTION: the knee side (pole perpendicular to hip -> foot target) is rate-limited like the elbow's: on a nearly
			// straight backward step the pole's perpendicular part flipped for one frame and the knee swung 12 cm sideways
			// (revived m04h backing away). anim.poleRateDegS (0 = old).
			if (Snap.PoleRateDegS > 0.f)
			{
				const FVector KAx = (Tg - Hip).GetSafeNormal();
				auto KPerp = [&KAx](const FVector& V) { const FVector Rw = V - KAx * FVector::DotProduct(V, KAx); return Rw.Size() > 1e-3 ? Rw.GetSafeNormal() : FVector::ZeroVector; };
				const FVector KWant = KPerp(KPole);
				const float KDt = Snap.Time - KneeSideT[s];
				const FVector KRaw = KneeSide[s] - KAx * FVector::DotProduct(KneeSide[s], KAx);
				FVector KPrev = KRaw.Size() > 0.3 ? KRaw.GetSafeNormal() : FVector::ZeroVector;
				if (KneeSideT[s] < 0.f || KDt < 0.f || KDt > 0.25f || KPrev.IsNearlyZero())
				{
					KPrev = KPerp(Knee - Hip);
					if (KPrev.IsNearlyZero()) KPrev = KWant;
				}
				FVector KOut = KPrev;
				if (!KWant.IsNearlyZero() && !KAx.IsNearlyZero() && !KPrev.IsNearlyZero())
				{
					const double KAng = FMath::Acos(FMath::Clamp(FVector::DotProduct(KPrev, KWant), -1.0, 1.0));
					const double KMax = FMath::DegreesToRadians(Snap.PoleRateDegS) * FMath::Clamp(KDt, 0.f, 0.1f);
					if (KAng <= KMax || KAng < 1e-4)
					{
						KOut = KWant;
					}
					else
					{
						FVector KTurn = FVector::CrossProduct(KPrev, KWant);
						if (KTurn.SizeSquared() < 1e-8) KTurn = KAx;
						KOut = FQuat(KAx, KMax * (FVector::DotProduct(KTurn, KAx) >= 0.0 ? 1.0 : -1.0)).RotateVector(KPrev).GetSafeNormal();
					}
				}
				if (!KOut.IsNearlyZero())
				{
					KneeSide[s] = KOut;
					KneeSideT[s] = Snap.Time;
					KPole = KOut;
				}
			}
			TwoBone(CS, Bn.Thigh[s], Bn.Calf[s], Bn.Foot[s], Tg, KPole, 1.f, &Fr);
		}
		FCSPose<FCompactPose>::ConvertComponentPosesToLocalPoses(MoveTemp(CS), Output.Pose);
	}

	void ApplyMeshFix(FCompactPose& Pose) const
	{
		const int32 N = FMath::Min(Pose.GetNumBones(), Mf.C.Num());
		for (int32 i = 0; i < N; ++i)
		{
			if (!Mf.Drive[i])
			{
				continue;
			}
			const int32 Pa = Mf.Parent[i];
			FTransform& L = Pose[FCompactPoseBoneIndex(i)];
			const FQuat Cp = (Pa >= 0 && Mf.Drive[Pa]) ? Mf.C[Pa] : FQuat::Identity;
			L.SetRotation((Cp.Inverse() * L.GetRotation() * Mf.C[i]).GetNormalized());
		}
	}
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
		int32 FingerSeg[2][5][3] = {};   // W13 HOSTILE: [hand][index middle ring pinky thumb][01 02 03] (-1 = missing)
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
			int32 Fgi = 0;
			for (const TCHAR* Fg : { TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky"), TEXT("thumb") })
			{
				int32 Sgi = 0;
				for (const TCHAR* Seg : { TEXT("_01"), TEXT("_02"), TEXT("_03") })
				{
					const int32 I = Find(BC, *(FString(Fg) + Seg + Sfx[s]));
					if (I >= 0) Bn.Fingers[s].Add(I);
					Bn.FingerSeg[s][Fgi][Sgi++] = I;   // W13 HOSTILE
				}
				++Fgi;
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
			if (Snap.bMeshFix)
			{
				// W11 MOTION: measure the stride on the pose the body really shows
				ResolveMeshFix(BC, Snap.Idle.Get());
				if (Mf.bAny) ApplyMeshFix(P.Pose);
			}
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
		float PlantPh = -1.f;   // W11 MOTION: left foot mid-stance phase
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
				if (s == 0) PlantPh = FMath::Frac((BestStart + 0.5f * (BestLen - 1)) / N);
			}
		}
		// W12 MOTION: the left plant was not found in MF_Unarmed_Jog_Bwd_Left / Jog_Bwd_Right / Jog_Right on any of the 13 meshes (the
		// ankle rises > 1.5 cm through a jog stance, so no run of 3 samples stayed near the lowest point): those clips ran on the
		// unaligned phase inside blends (feet out of step with the neighbour clip). The left mid-stance is now searched with a
		// widening height band (3 / 5 / 8 cm, the run must still be shorter than half the loop) when the 1.5 cm band finds none.
		// The stance speed above is unchanged. anim.plantFallback false = old.
		if (PlantPh < 0.f && BRBodyPhysCfg().bPlantFallback)
		{
			double MinZ = 1e9;
			for (int32 i = 0; i < N; ++i) MinZ = FMath::Min(MinZ, Fp[0][i].Z);
			for (const double Band : { 3.0, 5.0, 8.0 })
			{
				int32 BestStart = -1, BestLen = 0;
				for (int32 i = 0; i < N; ++i)
				{
					int32 L = 0;
					while (L < N && Fp[0][(i + L) % N].Z < MinZ + Band) ++L;
					if (L > BestLen) { BestLen = L; BestStart = i; }
				}
				if (BestStart >= 0 && BestLen >= 3 && BestLen < N / 2)
				{
					PlantPh = FMath::Frac((BestStart + 0.5f * (BestLen - 1)) / N);
					break;
				}
			}
		}
		const float Stance = Nf > 0 ? static_cast<float>(Sum / Nf) : 150.f;
		// W11 MOTION: steps per loop = how often the lower foot changes over the loop (natural cadence = steps / length)
		int32 Steps = 0;
		{
			int32 Prev = -1;
			for (int32 k = 0; k <= N; ++k)
			{
				const int32 i = k % N;
				const int32 Low = Fp[0][i].Z < Fp[1][i].Z - 2.0 ? 0 : (Fp[1][i].Z < Fp[0][i].Z - 2.0 ? 1 : Prev);
				if (Prev >= 0 && Low != Prev) ++Steps;
				Prev = Low;
			}
		}
		BRSetClipSteps(A, Snap.MeshKey, Steps, PlantPh);
		UBRHumanAnimInstance::SetClipSpeedCms(A, Snap.MeshKey, Stance, RootCms > 20.f ? RootCms : 0.f);
		UE_LOG(LogTemp, Log, TEXT("BRMOTION clip speed %s: %.0f cm/s (stance foot, %d samples), root %.0f cm/s, len %.2f s, stride %.0f cm, %d steps per loop (natural cadence %.2f /s), left plant at %.2f"),
		       *A->GetName(), Stance, Cnt, RootCms, Len, FMath::Max(Stance, RootCms) * Len, Steps, Steps / Len, PlantPh);
	}

	// ---- procedural helpers (component space) ----
	static FVector HorizNorm(const FVector& V, const FVector& Up, const FVector& Fallback)
	{
		const FVector H = V - Up * FVector::DotProduct(V, Up);
		return H.SizeSquared() > 1e-4 ? H.GetSafeNormal() : Fallback;
	}

	// W11 MOTION: knee pole = the clip's own knee side (offset of the knee from the hip-foot line); a nearly straight leg
	// (no reliable side) bends forward. With it a leg IK whose target is the clip's own foot returns the clip's own knee, so
	// switching the IK on / off (weight shift / crouch thresholds, stride warping) can never snap the knee.
	static FVector KneePole(const FVector& Hip, const FVector& Knee, const FVector& Foot, const FVector& Fwd)
	{
		const FVector Ax = (Foot - Hip).GetSafeNormal();
		const FVector Off = (Knee - Hip) - Ax * FVector::DotProduct(Knee - Hip, Ax);
		const FVector Fp = (Fwd - Ax * FVector::DotProduct(Fwd, Ax)).GetSafeNormal();
		const double W = FMath::Clamp((Off.Size() - 0.5) / 1.5, 0.0, 1.0);
		const FVector P = Off.GetSafeNormal() * W + Fp * (1.0 - W);
		return P.IsNearlyZero() ? Fwd : P.GetSafeNormal();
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
		// A small unforced shift between the large idle gestures. Keep the
		// feet planted by feeding it through the same pelvis and knee IK.
		const float Rest = (1.f - P.Freeze) * (1.f - P.Cower) * (1.f - P.GunAim) * (1.f - P.Prone) * (1.f - P.Kneel);
		const float Balance = 0.14f * Rest * (FMath::Sin(T * 0.88f + Sd) + 0.42f * FMath::Sin(T * 1.43f + Sd * 1.7f));
		const float Shift = FMath::Clamp(P.WeightShift + Balance, -1.f, 1.f) * Still * (1.f - P.Freeze * 0.7f);
		const double LegLen = (Loc(Bn.Calf[0]) - Loc(Bn.Thigh[0])).Size() + (Loc(Bn.Foot[0]) - Loc(Bn.Calf[0])).Size();
		// W13 HOSTILE: kneeling on the strong (right) knee and the bladed pre-attack stance (both 0 for ordinary humans)
		const float HsProneIn = FMath::Clamp(P.Prone, 0.f, 1.f);
		const float HsKneel = FMath::Clamp(P.Kneel, 0.f, 1.f) * Still * (1.f - HsProneIn);
		const float HsBlade = FMath::Clamp(P.Blade, 0.f, 1.f) * Still * (1.f - HsProneIn) * (1.f - HsKneel);
		if (Crouch > 0.005f || FMath::Abs(Shift) > 0.01f || HsKneel > 0.005f || HsBlade > 0.005f)
		{
			const FTransform Foot0 = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[0]));
			const FTransform Foot1 = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[1]));
			// W11 MOTION: the clip's own knee sides, taken before the pelvis moves (see KneePole)
			FVector KneeP[2];
			for (int32 s = 0; s < 2; ++s)
			{
				KneeP[s] = KneePole(Loc(Bn.Thigh[s]), Loc(Bn.Calf[s]), (s == 0 ? Foot0 : Foot1).GetLocation(), F);
			}
			FTransform Pv = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Pelvis));
			// a deep cower is a squat: the hips drop ~40 % of leg length and go back, the pelvis tilts forward
			FVector Off = -U * (Crouch * 0.40 * LegLen + FMath::Abs(Shift) * 0.8) - F * (Crouch * 0.12 * LegLen) + R * (Shift * 3.5);
			// W13 HOSTILE: kneel = the hips drop ~40 % of leg length over the strong knee; blade = strong side turned back, knees bent
			Off += -U * (HsKneel * Snap.HstKneelDrop * LegLen + HsBlade * 0.05 * LegLen) - F * (HsKneel * 0.05 * LegLen);
			Pv.SetLocation(Pv.GetLocation() + Off);
			Pv.SetRotation((Yaw(HsBlade * Snap.HstBladeYawDeg) * Flex(Crouch * 22.f + HsKneel * 6.f + HsBlade * 5.f) * Lat(-Shift * 2.5f) * Pv.GetRotation()).GetNormalized());
			SetOne(CS, Bn.Pelvis, Pv, 1.f);
			for (int32 s = 0; s < 2; ++s)
			{
				const FTransform& Ft = s == 0 ? Foot0 : Foot1;
				const FQuat FtR = Ft.GetRotation();
				const float Sgn = s == 0 ? -1.f : 1.f;
				FVector FootGoal = Ft.GetLocation();
				FVector KPole = Snap.bLegIkStable ? KneeP[s] : F + R * (0.25f * Sgn);
				if (HsKneel > 0.001f || HsBlade > 0.001f)
				{
					// W13 HOSTILE: the strong foot goes back (kneel: the shin flat behind the knee, on the toes), the other forward
					if (s == 1)
					{
						FootGoal += -F * (HsKneel * 0.46 * LegLen + HsBlade * 0.16 * LegLen) + R * (HsBlade * 0.04 * LegLen) + U * (HsKneel * 0.03 * LegLen);
					}
					else
					{
						FootGoal += F * (HsKneel * 0.30 * LegLen + HsBlade * 0.03 * LegLen);
					}
					KPole = FMath::Lerp(KPole, (F + (s == 0 ? U * 0.3 : -U * 0.5)).GetSafeNormal(), HsKneel).GetSafeNormal();
				}
				TwoBone(CS, Bn.Thigh[s], Bn.Calf[s], Bn.Foot[s], FootGoal, KPole, 1.f, &FtR);
			}
		}

		// ---- W13 HOSTILE 1b) prone: the whole body pitched forward onto the ground (legs follow the pelvis), toes pointing back ----
		const float HsProne = Smooth(HsProneIn);
		if (HsProne > 0.003f)
		{
			const double GroundZ = FMath::Min(Loc(Bn.Foot[0]).Z, Loc(Bn.Foot[1]).Z) - 8.0;
			FTransform Pv = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Pelvis));
			const FVector Piv = Pv.GetLocation();
			const double Lower = (Piv.Z - (GroundZ + 17.0)) * HsProne;
			Pv.SetRotation((Flex(88.f * HsProne) * Pv.GetRotation()).GetNormalized());
			Pv.SetLocation(Piv - U * Lower - F * (12.0 * HsProne));
			SetOne(CS, Bn.Pelvis, Pv, 1.f);
			for (int32 s = 0; s < 2; ++s)
			{
				FTransform Th = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Thigh[s]));
				Th.SetRotation((Yaw((s == 0 ? 9.f : -9.f) * HsProne) * Th.GetRotation()).GetNormalized());   // legs a little apart
				SetOne(CS, Bn.Thigh[s], Th, 1.f);
				FTransform Tf = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Foot[s]));
				Tf.SetRotation((Flex(70.f * HsProne) * Tf.GetRotation()).GetNormalized());   // toes back along the ground
				SetOne(CS, Bn.Foot[s], Tf, 1.f);
			}
		}
		// ---- W13 HOSTILE: where the held weapon / camera points (component space), clamped to what a body can turn to ----
		const bool HsAny = P.HeldKind != 0 || P.Waist > 0.001f || P.Reach > 0.001f;
		const float HsAimW = FMath::Clamp(FMath::Max3(P.GunAim, P.CameraEye, 0.5f * P.PhoneUp), 0.f, 1.f);
		FVector HsA = F;
		float HsAimYaw = 0.f, HsAimPitch = 0.f;
		if (HsAny)
		{
			const FVector Eye0 = Loc(Bn.Head) + U * 8.0 + F * 8.0;
			if (!Snap.AimCS.IsNearlyZero())
			{
				HsA = (Snap.AimCS - Eye0).GetSafeNormal();
			}
			const FVector H = HorizNorm(HsA, U, F);
			HsAimYaw = FMath::Clamp(FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(H, R), FVector::DotProduct(H, F))), -75.f, 75.f);
			HsAimPitch = FMath::Clamp(FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(FVector::DotProduct(HsA, U), -1.0, 1.0))), -65.f, 60.f);
			const float Yr = FMath::DegreesToRadians(HsAimYaw), Pr = FMath::DegreesToRadians(HsAimPitch);
			HsA = ((F * FMath::Cos(Yr) + R * FMath::Sin(Yr)) * FMath::Cos(Pr) + U * FMath::Sin(Pr)).GetSafeNormal();
		}

		// ---- 2) spine -> neck -> head: hunch / cower / plead lean, breathing, sway, limp lean, look-at ----
		{
			float SpineFlex = 10.f * P.Hunch + 32.f * P.Cower + 10.f * P.Protect + 7.f * P.Plead - 4.f * P.Surrender + Crouch * 8.f;
			float NeckFlex = 6.f * P.Hunch + 20.f * P.Cower + 8.f * P.Protect + 2.f * P.Plead;
			float HeadFlex = 4.f * P.Hunch + 14.f * P.Cower + 8.f * P.Protect + 4.f * P.Surrender;
			float HeadLat = 6.f * P.Plead * FMath::Sin(Sd);
			float SpineLat = -Shift * 1.5f;
			// W13 HOSTILE: bladed forward lean, prone (chest propped on the elbows, face forward), rifle cheek weld / camera at
			// the eye (head tilted onto the stock), the torso pitched with the aim
			const float HsRifleW = (P.HeldKind == 2 || P.HeldKind == 3) ? FMath::Max(P.GunAim, 0.6f * P.GunLow) : 0.f;
			SpineFlex += 6.f * HsBlade - Snap.HstProneLiftDeg * HsProne + 2.f * P.Settle - 0.45f * HsAimPitch * HsAimW * (1.f - HsProne);
			NeckFlex += -24.f * HsProne;
			HeadFlex += -14.f * HsProne + 7.f * HsRifleW + 5.f * P.CameraEye;
			HeadLat += 9.f * HsRifleW + 4.f * P.CameraEye;
			// breathing (rest 12-18 /min, fear / exertion up to ~40 /min) and slow postural sway (0.1-0.2 Hz, ~0.5 deg);
			// attentive immobility (freezing) holds both
			const float Hold = 1.f - 0.8f * P.Freeze;
			const float BreathAmp = FMath::Lerp(0.8f, 2.6f, P.Breath) * Hold;
			const float Br = FMath::Sin(Snap.BreathPh) + 0.17f * FMath::Sin(2.f * Snap.BreathPh);
			SpineFlex += BreathAmp * Br * 0.5f;
			NeckFlex -= BreathAmp * Br * 0.18f;
			HeadLat += 1.6f * Rest * Still * FMath::Sin(Sd + T * 0.59f);
			SpineLat += 0.6f * Hold * Still * FMath::Sin(T * 2.f * PI / (7.f + 4.f * Snap.Seed) + Sd);
			const float HeadYawLife = 1.5f * Hold * FMath::Sin(T * 2.f * PI / (9.f + 3.f * Snap.Seed) + Sd * 0.7f);
			// pleading: small nods with the speech
			HeadFlex += 3.f * P.Talk * FMath::Sin(Snap.TalkPh * 2.f);
			// limp (antalgic gait): the trunk leans over the painful leg while it carries the weight
			if (P.Limp > 0.01f && Moving > 0.05f && P.LimpSide != 0)
			{
				const int32 Hs = P.LimpSide < 0 ? 0 : 1;
				// Ease through double support. Switching at equal foot height
				// used to jump the whole torso nine degrees in one frame.
				const float HeightDelta = static_cast<float>(Loc(Bn.Foot[1 - Hs]).Z - Loc(Bn.Foot[Hs]).Z);
				const float Stance = Smooth(0.5f + HeightDelta / 8.f);
				SpineLat += FMath::Lerp(-2.f, 7.f, Stance) * P.Limp * Moving * static_cast<float>(P.LimpSide);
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
				// W11 MOTION: ... but a target crossing straight behind still flipped the clamp from +80 to -80 in one frame (the
				// whole neck / upper spine twisted ~45 deg in a frame while walking / turning). People turn the body rather than
				// look over the shoulder: the look-at fades out between 95 and 140 deg, so it is zero where the sides meet.
				const float BehindFade = Snap.bLookFade ? 1.f - Smooth((FMath::Abs(LookYaw) - 95.f) / 45.f) : 1.f;
				LookYaw = FMath::Clamp(LookYaw, -80.f, 80.f) * P.Look * (1.f - 0.6f * P.Cower) * BehindFade;
				LookPitch = FMath::Clamp(LookPitch, -45.f, 35.f) * P.Look * (1.f - 0.8f * P.Cower) * BehindFade;
			}
			if (P.LookAway > 0.01f)
			{
				FVector Td = HorizNorm(Snap.ThreatCS - HeadP, U, F);
				const float ThYaw = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Td, R), FVector::DotProduct(Td, F)));
				LookYaw = FMath::Lerp(LookYaw, -FMath::Sign(ThYaw == 0.f ? 1.f : ThYaw) * 40.f, P.LookAway);
				LookPitch = FMath::Lerp(LookPitch, -20.f, P.LookAway);
			}
			LookYaw += HeadYawLife * Still;
			// W13 HOSTILE: the spine turns the shoulders onto the aim (squaring up out of the blade); the head keeps its look-at
			const float HsSpineYaw = HsAny ? FMath::Clamp(HsAimYaw * HsAimW - HsBlade * Snap.HstBladeYawDeg * 0.7f * HsAimW, -60.f, 60.f) * (1.f - 0.7f * HsProne) : 0.f;
			LookYaw -= HsSpineYaw;
			LookYaw *= 1.f - 0.6f * HsProne;
			// W11 MOTION: the head / neck / upper spine turn at a human rate (<= lookRateDegS): the world-space look target is
			// smoothed, so a target that jumps (a hand at the chest -> a far threat when the watch gesture ends, the target
			// crossing behind) swept the look direction ~90 deg in a frame (W11 probe: head 15 cm in one frame)
			if (Snap.bLookFade)
			{
				const float Dt = FMath::Clamp(Snap.Time - LookT, 0.f, 0.1f);
				const float MaxStep = Snap.LookRateDegS * Dt;
				if (Snap.Time < LookT || LookT < 0.f)
				{
					LookYawS = LookYaw;
					LookPitchS = LookPitch;
				}
				LookYawS += FMath::Clamp(LookYaw - LookYawS, -MaxStep, MaxStep);
				LookPitchS += FMath::Clamp(LookPitch - LookPitchS, -MaxStep, MaxStep);
				LookYaw = LookYawS;
				LookPitch = LookPitchS;
				LookT = Snap.Time;
			}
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
				const FQuat Inc = Yaw(LookYaw * Lf + (i < 5 ? HsSpineYaw * 0.2f : 0.f)) * Flex(Fl - LookPitch * Lf) * Lat(La);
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
			                   FMath::Lerp(0.5f, 2.f, P.Breath) * (1.f - 0.8f * P.Freeze) * FMath::Sin(Snap.BreathPh - 0.22f + 0.08f * Side);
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
		// ---- W13 HOSTILE 4a) held item: arm goals (wrist position, elbow pole, finger + palm directions) per channel ----
		// The item is attached to hand_r in the hand frame (fingers, index side, palm normal; the same knuckle frame as above), so
		// placing the WRIST so that the item's grip lands on the wanted point, with the fingers / palm turned to the item's
		// axes, puts the item exactly there. Guns: the bore along HsA (eye -> aim point), the grip tilted down by the grip angle.
		struct FHsGoal
		{
			FVector Pos = FVector::ZeroVector, Pole = FVector::ZeroVector, Fi = FVector::ZeroVector, Pa = FVector::ZeroVector;
			float W = 0.f;
		};
		FHsGoal HsG[2][6];
		int32 HsN[2] = { 0, 0 };
		auto HsAdd = [&HsG, &HsN](int32 Arm, const FVector& Pos, const FVector& Pole, const FVector& Fi, const FVector& Pa, float W)
		{
			if (W > 0.001f && HsN[Arm] < 6)
			{
				FHsGoal& Gl = HsG[Arm][HsN[Arm]++];
				Gl.Pos = Pos;
				Gl.Pole = Pole;
				Gl.Fi = Fi;
				Gl.Pa = Pa;
				Gl.W = FMath::Min(1.f, W);
			}
		};
		if (HsAny && Bn.bArms)
		{
			const FVector HsEye = HeadP + U * 8.0 + F * 8.0;      // head bone -> between the eyes
			const FVector HsMouth = HeadP + F * 9.0 - U * 1.0;
			const FVector ShR = Loc(Bn.Upper[1]);
			const double LtR = (Loc(Bn.Lower[1]) - ShR).Size() + (Loc(Bn.Hand[1]) - Loc(Bn.Lower[1])).Size();
			const FVector HipR = Loc(Bn.Thigh[1]);
			auto Frame = [&U, &F](const FVector& Dir, FVector& OutUp, FVector& OutRt)
			{
				OutUp = U - Dir * FVector::DotProduct(Dir, U);
				OutUp = OutUp.SizeSquared() > 1e-4 ? OutUp.GetSafeNormal() : F;
				OutRt = FVector::CrossProduct(OutUp, Dir).GetSafeNormal();   // UE: Cross(Up, Fwd) = Right
			};
			auto PitchDir = [&Frame](const FVector& Dir, float Deg)
			{
				FVector Up, Rt;
				Frame(Dir, Up, Rt);
				const float Rd = FMath::DegreesToRadians(Deg);
				return (Dir * FMath::Cos(Rd) + Up * FMath::Sin(Rd)).GetSafeNormal();
			};
			// strong hand on a grip: fingers along the bore tilted down by the grip angle, index side up, palm onto the item's left side
			auto GripHand = [this](const FVector& Grip, const FVector& Dir, const FVector& Up, const FVector& Rt, FVector& OutWrist, FVector& OutFi, FVector& OutPa)
			{
				const float Tr = FMath::DegreesToRadians(Snap.HstTiltDeg);
				OutFi = (Dir * FMath::Cos(Tr) - Up * FMath::Sin(Tr)).GetSafeNormal();
				const FVector Ac = (Up * FMath::Cos(Tr) + Dir * FMath::Sin(Tr)).GetSafeNormal();
				OutPa = -Rt;
				OutWrist = Grip - (OutFi * Snap.HstGripCm.X + Ac * Snap.HstGripCm.Y + OutPa * Snap.HstGripCm.Z);
			};
			const int32 Kind = P.HeldKind;
			const bool bPistol = Kind == 1, bLong = Kind == 2 || Kind == 3;
			// pistol: two-hand isosceles on the eye line / low ready ~40 deg down; the support hand wraps the strong hand
			if (bPistol && P.GunAim + P.GunLow > 0.001f)
			{
				for (int32 m = 0; m < 2; ++m)
				{
					const float W = m == 0 ? P.GunAim : P.GunLow;
					if (W <= 0.001f) continue;
					const FVector Dir = m == 0 ? HsA : PitchDir(HsA, Snap.HstLowPitchDeg);
					FVector Up, Rt;
					Frame(Dir, Up, Rt);
					const double Reach = (m == 0 ? Snap.HstPistolReach : Snap.HstPistolReach * 0.75f) * LtR;
					const FVector Base = m == 0 ? HsEye - Up * Snap.HstSightDropCm : HsEye - U * 24.0;
					const FVector C0 = Base - ShR;
					const double B = FVector::DotProduct(Dir, C0), Cc = FVector::DotProduct(C0, C0) - Reach * Reach;
					const double Disc = B * B - Cc;
					const double D = FMath::Max(15.0, Disc > 0.0 ? -B + FMath::Sqrt(Disc) : -B);
					FVector Wr, Fi, Pa;
					GripHand(Base + Dir * D, Dir, Up, Rt, Wr, Fi, Pa);
					HsAdd(1, Wr, R * 0.6 - U * 0.8, Fi, Pa, W);
					HsAdd(0, Wr - Rt * 6.5 + Dir * 1.5 - Up * 1.5, -R * 0.6 - U * 0.8, (Fi + Rt * 0.45).GetSafeNormal(), (Rt * 0.85 + Up * 0.25).GetSafeNormal(), W);
				}
			}
			// pistol hanging in the strong hand at the side, muzzle at the ground ahead
			if (bPistol && P.GunSide > 0.001f)
			{
				const FVector Dir = (F * 0.55 - U * 0.83).GetSafeNormal();
				FVector Up, Rt;
				Frame(Dir, Up, Rt);
				const float Tr = FMath::DegreesToRadians(Snap.HstTiltDeg);
				const FVector Fi = (Dir * FMath::Cos(Tr) - Up * FMath::Sin(Tr)).GetSafeNormal();
				HsAdd(1, ShR - U * (LtR * 0.90) + F * (LtR * 0.12) + R * (LtR * 0.06), R * 0.3 - F * 0.7, Fi, -Rt, P.GunSide);
			}
			// long gun shouldered (aim / low ready): butt in the strong shoulder pocket, support hand under the handguard
			if (bLong && P.GunAim + P.GunLow > 0.001f)
			{
				for (int32 m = 0; m < 2; ++m)
				{
					const float W = m == 0 ? P.GunAim : P.GunLow;
					if (W <= 0.001f) continue;
					const FVector Dir = m == 0 ? HsA : PitchDir(HsA, Snap.HstLowPitchDeg);
					FVector Up, Rt;
					Frame(Dir, Up, Rt);
					const FVector Pocket = ShR + F * Snap.HstShoulderFwdCm - R * 5.0 - U * 3.0;
					const FVector Grip = Pocket + Dir * Snap.HstStockCm - Up * Snap.HstBoreUpCm;
					FVector Wr, Fi, Pa;
					GripHand(Grip, Dir, Up, Rt, Wr, Fi, Pa);
					HsAdd(1, Wr, R * 0.75 - U * 0.65, Fi, Pa, W);
					const FVector Hg = Grip + Dir * Snap.HstSupportFwdCm + Up * (Snap.HstBoreUpCm - 4.5);
					const FVector FiL = (Rt * 0.75 + Dir * 0.55).GetSafeNormal();
					const FVector PaL = (Up * 0.85 + Rt * 0.3).GetSafeNormal();
					HsAdd(0, Hg - FiL * 7.0 - PaL * 3.5, -U * 0.9 - R * 0.35, FiL, PaL, W);
				}
			}
			// long gun carried at the hip, muzzle down-forward across the body (patrol carry)
			if (bLong && P.GunSide > 0.001f)
			{
				const FVector Dir = (F * 0.62 - U * 0.62 - R * 0.25).GetSafeNormal();
				FVector Up, Rt;
				Frame(Dir, Up, Rt);
				const FVector Pocket = HipR + U * 20.0 + F * 8.0 + R * 6.0;
				const FVector Grip = Pocket + Dir * Snap.HstStockCm - Up * Snap.HstBoreUpCm;
				FVector Wr, Fi, Pa;
				GripHand(Grip, Dir, Up, Rt, Wr, Fi, Pa);
				HsAdd(1, Wr, R * 0.6 - F * 0.5, Fi, Pa, P.GunSide);
				const FVector Hg = Grip + Dir * Snap.HstSupportFwdCm + Up * (Snap.HstBoreUpCm - 4.5);
				const FVector FiL = (Rt * 0.75 + Dir * 0.55).GetSafeNormal();
				const FVector PaL = (Up * 0.85 + Rt * 0.3).GetSafeNormal();
				HsAdd(0, Hg - FiL * 7.0 - PaL * 3.5, -U * 0.7 - R * 0.5, FiL, PaL, P.GunSide);
			}
			// strong hand to the waistband in front of the strong hip (security check, the start of a draw from concealment)
			if (P.Waist > 0.001f)
			{
				const FVector Tg = HipR + U * 10.0 + F * 10.0 + R * 1.0;
				const FVector Fi = (-U * 0.8 + F * 0.25).GetSafeNormal();
				HsAdd(1, Tg - Fi * 8.0, R * 0.6 - F * 0.7, Fi, (-F * 0.6 - R * 0.5).GetSafeNormal(), P.Waist);
			}
			// a civilian's reach into the jacket: the strong hand slides under the left lapel (inside pocket), palm in
			if (P.Reach > 0.001f)
			{
				const FVector Tg = ChestP + F * 13.0 - R * 9.0 - U * 4.0;
				const FVector Fi = (-U * 0.7 - R * 0.5 + F * 0.1).GetSafeNormal();
				HsAdd(1, Tg - Fi * 7.0, R * 0.7 - U * 0.6, Fi, -F, P.Reach);
			}
			// long-lens camera at the right eye (grip on the camera's right side), support hand under the lens
			if (Kind == 5 && P.CameraEye > 0.001f)
			{
				FVector Up, Rt;
				Frame(HsA, Up, Rt);
				const FVector Grip = HsEye + Rt * 9.0 + HsA * 9.0 - Up * 4.0;
				FVector Wr, Fi, Pa;
				GripHand(Grip, HsA, Up, Rt, Wr, Fi, Pa);
				HsAdd(1, Wr, R * 0.7 - U * 0.7, Fi, Pa, P.CameraEye);
				const FVector Lens = HsEye + HsA * (12.0 + 0.55 * Snap.HstSupportFwdCm) - Up * 8.0;
				const FVector FiL = (Rt * 0.7 + HsA * 0.6).GetSafeNormal();
				HsAdd(0, Lens - FiL * 6.0 - Up * 3.0, -U * 0.9 - R * 0.3, FiL, Up, P.CameraEye);
			}
			// phone held up in front of the face (filming / reading), screen to the eyes
			if ((Kind == 4 || Kind == 6) && P.PhoneUp > 0.001f)
			{
				const FVector Fi = (U * 0.92 + HsA * 0.1).GetSafeNormal();
				HsAdd(1, HsEye + HsA * 30.0 - U * 16.0 + R * 3.0, R * 0.5 - U * 0.8, Fi, -HsA, P.PhoneUp);
			}
			// phone to the ear
			if (Kind == 4 && P.PhoneEar > 0.001f)
			{
				const FVector Fi = (U * 0.85 + F * 0.2).GetSafeNormal();
				HsAdd(1, HeadP + R * 11.0 - U * 8.0 + F * 1.0, R * 0.4 - U * 0.7 + F * 0.4, Fi, -R, P.PhoneEar);
			}
			// radio to the mouth
			if (Kind == 6 && P.RadioMouth > 0.001f)
			{
				HsAdd(1, HsMouth + F * 6.0 + R * 3.5 - U * 7.0, R * 0.5 - U * 0.8, U, -R, P.RadioMouth);
			}
			// carried in the strong hand: a tool upright beside the body (the handle through the fist), anything else at the side
			if (P.ItemHold > 0.001f && Kind == 9)
			{
				// a charge / pail carried against the chest with both hands on its sides
				const FVector ChestC = ChestP + F * 24.0 - U * 22.0;
				HsAdd(1, ChestC + R * 15.0 - F * 4.0, R * 0.6 - U * 0.8, (F * 0.7 - U * 0.5).GetSafeNormal(), -R, P.ItemHold);
				HsAdd(0, ChestC - R * 15.0 - F * 4.0, -R * 0.6 - U * 0.8, (F * 0.7 - U * 0.5).GetSafeNormal(), R, P.ItemHold);
			}
			if (P.ItemHold > 0.001f && !bPistol && !bLong && Kind != 9)
			{
				if (Kind == 8)
				{
					HsAdd(1, HipR + R * 14.0 + F * 10.0 + U * 10.0, R * 0.5 - F * 0.6, F, -R, P.ItemHold);
				}
				else
				{
					HsAdd(1, ShR - U * (LtR * 0.90) + F * (LtR * 0.10) + R * (LtR * 0.05), R * 0.3 - F * 0.7, (-U * 0.9 + F * 0.25).GetSafeNormal(), (-R * 0.9 + F * 0.1).GetSafeNormal(), P.ItemHold);
				}
			}
		}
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
			// W13 HOSTILE: held item goals (computed above)
			for (int32 k = 0; k < HsN[s]; ++k)
			{
				const FHsGoal& Hg = HsG[s][k];
				G.Add(Hg.Pos, Hg.Pole, Hg.Fi, Hg.Pa, Hg.W * Free);
			}
			// idle gestures: hands on hips, hands clasped in front, hand to the face, checking the wrist
			const bool bOne = (s == 0) == (P.GestureSide < 0);
			// W11 MOTION: per-arm smoothed weights (no one-frame hand swap when the gesture side changes)
			float Gw[4];
			for (int32 g = 0; g < 4; ++g)
			{
				Gw[g] = P.bGestureArm ? P.GestureArm[g][s] : (g < 2 || bOne ? P.Gesture[g] : 0.f);
			}
			if (Gw[0] > 0.001f)
			{
				const FVector Hip = Loc(Bn.Thigh[s]);
				G.Add(Hip + Rs * (Lt * 0.13) + U * (Lt * 0.22) + F * (Lt * 0.01), Rs - F * 0.6, -U * 0.4 + F * 0.8, -Rs, Gw[0]);
			}
			if (Gw[1] > 0.001f)
			{
				G.Add(PelvisP + F * (Lt * 0.27) + U * (Lt * 0.06) + Rs * (Lt * 0.03), Rs * 0.7 - F * 0.3 - U * 0.5, -Rs * 0.6 + F * 0.4 - U * 0.5, -Rs + U * 0.2,
				      Gw[1]);
			}
			if (Gw[2] > 0.001f)
			{
				G.Add(HeadP + F * (Lt * 0.13) + Rs * (Lt * 0.07) - U * (Lt * 0.10), Rs * 0.5 - U + F * 0.3, U, -F - Rs * 0.3, Gw[2]);
			}
			if (Gw[3] > 0.001f)
			{
				G.Add(ChestP + F * (Lt * 0.40) + Rs * (Lt * 0.02) - U * (Lt * 0.10), Rs - U * 0.8, -Rs * 0.7 + F * 0.5, -U, Gw[3]);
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
			// W12 MOTION: relaxed hanging arms while idle. MM_Idle on these bodies holds the arms ~15 deg out from the body
			// (hands 13-15 cm outside the shoulders, 20-25 cm outside the hip joints), straight and still: through a scope at
			// 7-30 m they read as a stiff A-stance. Idle arms without another goal are brought in toward the body (abduction
			// down to armRelax.abductionDeg, at most maxAdductDeg), the elbow a few degrees softer and a slow, small swing.
			// Fades out with locomotion, gestures, hands-up / cower and a limp arm. anim.armRelax.weight 0 = off.
			{
				const float RxWr = Snap.ArmRelaxW * FMath::Clamp(Snap.IdleW, 0.f, 1.f) * (1.f - FMath::Min(1.f, G.W)) * (1.f - P.ArmLimp[s]);
				if (RxWr > 0.001f)
				{
					const FVector RxSh0 = Loc(Bn.Upper[s]);
					const FVector RxHa0 = Loc(Bn.Hand[s]);
					const FVector RxDArm = RxHa0 - RxSh0;
					const double RxDOut = FVector::DotProduct(RxDArm, Rs), RxDDown = -FVector::DotProduct(RxDArm, U), RxDFwd = FVector::DotProduct(RxDArm, F);
					const double RxPlane = FMath::Sqrt(RxDOut * RxDOut + RxDDown * RxDDown);
					if (RxDDown > 5.0 && RxPlane > 5.0)
					{
						const float RxAbd = FMath::RadiansToDegrees(static_cast<float>(FMath::Atan2(RxDOut, RxDDown)));
						const float RxNewAbd = RxAbd - FMath::Clamp(RxAbd - Snap.ArmRelaxAbdDeg, 0.f, Snap.ArmRelaxMaxDeg) * RxWr;
						const float RxSwing = Snap.ArmRelaxSwingDeg * RxWr * FMath::Sin(T * (0.55f + 0.1f * s) + Sd * 1.9f + 1.3f * s);
						const double RxAr = FMath::DegreesToRadians(RxNewAbd);
						const FVector RxDTg = (-U * FMath::Cos(RxAr) + Rs * FMath::Sin(RxAr)) * RxPlane + F * (RxDFwd + RxPlane * FMath::Tan(FMath::DegreesToRadians(RxSwing)));
						const FQuat RxQa = FQuat::FindBetweenNormals(RxDArm.GetSafeNormal(), RxDTg.GetSafeNormal());
						FTransform RxTu = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Upper[s]));
						RxTu.SetRotation((RxQa * RxTu.GetRotation()).GetNormalized());
						SetOne(CS, Bn.Upper[s], RxTu, 1.f);
					}
					// softer elbow: flex about the elbow's own hinge (upper x fore), in the direction that bends it more
					const FVector RxSh1 = Loc(Bn.Upper[s]), RxEl1 = Loc(Bn.Lower[s]), RxHa1 = Loc(Bn.Hand[s]);
					const FVector RxUa = (RxEl1 - RxSh1).GetSafeNormal(), RxFa = (RxHa1 - RxEl1).GetSafeNormal();
					const FVector RxHx = FVector::CrossProduct(RxUa, RxFa);
					const float RxFlex = Snap.ArmRelaxElbowDeg * RxWr;
					if (RxFlex > 0.05f && RxHx.Size() > 0.05)
					{
						const FVector RxHn = RxHx.GetSafeNormal();
						const float RxRad = FMath::DegreesToRadians(RxFlex);
						FQuat RxQe(RxHn, RxRad);
						if (FVector::DotProduct(RxUa, RxQe.RotateVector(RxFa)) > FVector::DotProduct(RxUa, FQuat(RxHn, -RxRad).RotateVector(RxFa)))
						{
							RxQe = FQuat(RxHn, -RxRad);   // the other sign bends it more (smaller dot = larger angle)
						}
						FTransform RxTl = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Lower[s]));
						RxTl.SetRotation((RxQe * RxTl.GetRotation()).GetNormalized());
						SetOne(CS, Bn.Lower[s], RxTl, 1.f);
					}
				}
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
			// W12 MOTION: the IK pole is the weight-average of the active goals' poles (hands on hips: back, surrender: down /
			// out, ...): while one goal fades into another the average swings through the shoulder -> goal axis and the elbow
			// side flipped in ONE frame (W12 probe: 11-15 cm elbow / forearm pops at the start of surrender from a gesture).
			// The elbow side (the pole's part perpendicular to the shoulder -> goal axis) now turns at most poleRateDegS.
			FVector PoleUse = Pole.GetSafeNormal();
			if (Snap.PoleRateDegS > 0.f)
			{
				const FVector PeAx = (Goal - Sh).GetSafeNormal();
				auto PePerp = [&PeAx](const FVector& V) { return (V - PeAx * FVector::DotProduct(V, PeAx)).GetSafeNormal(); };
				const FVector PeWant = PePerp(PoleUse);
				const float PeEDt = Snap.Time - ElbowSideT[s];
				// the stored side can fall onto the (moving) shoulder -> goal axis: then its perpendicular part is short and its
				// direction noise; continue from where the elbow really is instead (no jump to the target side)
				const FVector PeRaw = ElbowSide[s] - PeAx * FVector::DotProduct(ElbowSide[s], PeAx);
				FVector PePrev = PeRaw.Size() > 0.3 ? PeRaw.GetSafeNormal() : FVector::ZeroVector;
				if (ElbowSideT[s] < 0.f || PeEDt < 0.f || PeEDt > 0.25f || PePrev.IsNearlyZero())
				{
					PePrev = PePerp(Loc(Bn.Lower[s]) - Sh);
					if (PePrev.IsNearlyZero()) PePrev = PeWant;
				}
				FVector PeOut = PePrev;
				if (!PeWant.IsNearlyZero() && !PeAx.IsNearlyZero())
				{
					const double PeAng = FMath::Acos(FMath::Clamp(FVector::DotProduct(PePrev, PeWant), -1.0, 1.0));
					const double PeMaxA = FMath::DegreesToRadians(Snap.PoleRateDegS) * FMath::Clamp(PeEDt, 0.f, 0.1f);
					if (PeAng <= PeMaxA || PeAng < 1e-4)
					{
						PeOut = PeWant;
					}
					else
					{
						// turn about the shoulder -> goal axis (the side of the turn = the shorter way; exactly opposite: toward
						// where the elbow is now)
						FVector PeTurn = FVector::CrossProduct(PePrev, PeWant);
						if (PeTurn.SizeSquared() < 1e-8) PeTurn = PeAx;
						const double PeSgn = FVector::DotProduct(PeTurn, PeAx) >= 0.0 ? 1.0 : -1.0;
						PeOut = FQuat(PeAx, PeMaxA * PeSgn).RotateVector(PePrev).GetSafeNormal();
					}
				}
				if (!PeOut.IsNearlyZero())
				{
					ElbowSide[s] = PeOut;
					ElbowSideT[s] = Snap.Time;
					PoleUse = PeOut;
				}
			}
			TwoBone(CS, Bn.Upper[s], Bn.Lower[s], Bn.Hand[s], Goal, PoleUse, Alpha, nullptr);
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

		// ---- W13 HOSTILE 4b) a hand holding something closes round it: each finger segment flexes about the knuckle line
		// (index -> pinky) toward the palm; the strong index finger stays straighter along the trigger guard on a gun ----
		if (HsAny && bHandFrame)
		{
			for (int32 s = 0; s < 2; ++s)
			{
				float Wg = 0.f;
				for (int32 k = 0; k < HsN[s]; ++k) Wg = FMath::Max(Wg, HsG[s][k].W);
				Wg *= 1.f - P.ArmLimp[s];
				if (Wg < 0.01f || Bn.Hand[s] < 0 || FingerL[s].IsNearlyZero()) continue;
				const bool bGunHand = s == 1 && (P.HeldKind >= 1 && P.HeldKind <= 3);
				const bool bThin = P.HeldKind == 4 || P.HeldKind == 7;   // phone / wallet: a flat grip
				const FQuat Hq = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bn.Hand[s])).GetRotation();
				const FVector Fcs = Hq.RotateVector(FingerL[s]).GetSafeNormal();
				const FVector Ncs = Hq.RotateVector(PalmL[s]).GetSafeNormal();
				const FVector Ax = FVector::CrossProduct(Ncs, Fcs).GetSafeNormal();
				if (Ax.IsNearlyZero()) continue;
				const float Sg = FVector::DotProduct(FQuat(Ax, 0.1).RotateVector(Fcs), Ncs) > FVector::DotProduct(Fcs, Ncs) ? 1.f : -1.f;
				static const float CurlGrip[3] = { 52.f, 62.f, 38.f };
				for (int32 f = 0; f < 4; ++f)
				{
					const float Kf = (bGunHand && f == 0) ? 0.35f : (bThin ? 0.55f : 1.f);
					for (int32 g = 0; g < 3; ++g)
					{
						const int32 Bi = Bn.FingerSeg[s][f][g];
						if (Bi < 0) continue;
						FTransform Tf = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bi));
						Tf.SetRotation((FQuat(Ax, FMath::DegreesToRadians(CurlGrip[g] * Kf * Wg) * Sg) * Tf.GetRotation()).GetNormalized());
						SetOne(CS, Bi, Tf, 1.f);
					}
				}
				// thumb: wraps a little toward the fingers
				for (int32 g = 1; g < 3; ++g)
				{
					const int32 Bi = Bn.FingerSeg[s][4][g];
					if (Bi < 0) continue;
					FTransform Tf = CS.GetComponentSpaceTransform(FCompactPoseBoneIndex(Bi));
					Tf.SetRotation((FQuat(Fcs, FMath::DegreesToRadians(18.f * Wg) * Sg) * Tf.GetRotation()).GetNormalized());
					SetOne(CS, Bi, Tf, 1.f);
				}
			}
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
		SpeedBS = 0.f;
		return;
	}
	for (int32 i = 0; i < 8; ++i)
	{
		for (UAnimSequence* A : { WalkClips[i].Get(), JogClips.IsValidIndex(i) ? JogClips[i].Get() : nullptr })
		{
			if (A && ClipSpeedCms(A, Out.MeshKey) < 0.f) Out.Measure.Add(A);
		}
	}
	// W12 MOTION: the clip playback / stride followed the body's real speed through a 0.12 s lag: while starting (2.5 m/s^2) or
	// stopping (4 m/s^2) the legs ran 0.25-0.5 m/s behind the ground speed and the planted foot skated ~20 cm/s (W12 probe:
	// anim speed 0.74 vs body 1.00 m/s). The brain's speed is already acceleration-limited: the lag is now anim.speedTauS
	// (0.03 s; 0.12 = old).
	SpeedS += (SpeedIn - SpeedS) * Exp01(Dt, BRBodyPhysCfg().SpeedTauS);
	SpeedBS += (SpeedIn - SpeedBS) * Exp01(Dt, 0.12f);   // W12 MOTION: the clip BLEND (walk / jog, idle / walk) keeps the old 0.12 s smoothing

	if (SpeedIn > 0.05f)
	{
		const FVector2D Want(FMath::Cos(FMath::DegreesToRadians(DirIn)), FMath::Sin(FMath::DegreesToRadians(DirIn)));
		// W12 MOTION: the motion direction (which of the 8 direction clips play) followed the brain with a vector lerp (8 /s).
		// A reversal (backing away -> walking, a running U-turn) shrank the vector through ~0 and the direction flipped in a
		// frame or two; a fast steer swept Fwd_Right -> Right -> Bwd_Right in 0.1 s. Those clips hold the feet in opposite
		// places at the same gait phase, so the feet swapped in ~3 frames (W12 probe: m04h backing away in surrender, toe pops
		// 9-25 cm; f01h after a running U-turn, foot swept 40 cm across the body). The direction now turns along the circle at
		// most anim.dirRateDegS (0 = old lerp).
		const float DirRate = BRBodyPhysCfg().DirRateDegS;
		if (DirRate > 0.f && !DirS.IsNearlyZero())
		{
			const float Cur = static_cast<float>(FMath::Atan2(DirS.Y, DirS.X));
			const float Tgt = FMath::DegreesToRadians(DirIn);
			const float MaxStep = FMath::DegreesToRadians(DirRate) * Dt;
			const float NewA = Cur + FMath::Clamp(FMath::FindDeltaAngleRadians(Cur, Tgt), -MaxStep, MaxStep);
			DirS = FVector2D(FMath::Cos(NewA), FMath::Sin(NewA));
		}
		else
		{
			DirS = FMath::Lerp(DirS, Want, FMath::Clamp(Dt * 8.f, 0.f, 1.f)).GetSafeNormal();
		}
		if (DirS.IsNearlyZero()) DirS = Want;
	}
	TurnS += (FMath::Clamp(YawRateIn / 120.f, -1.f, 1.f) - TurnS) * Exp01(Dt, 0.15f);
	const float S = SpeedS;
	// W12 MOTION: the weights between clips follow the slower blend speed (a fast walk -> jog crossfade at the start of a flee
	// swapped the feet, 16-22 cm toe pops); the phase / stride below follow the real speed (no skating while starting / stopping)
	const float Sb = SpeedTauFast() ? SpeedBS : S;
	float WWalk = 1.f, WJog = 0.f;
	if (Sb > WalkMaxMsData && JogClips.Num() >= 8)
	{
		WJog = FMath::Clamp((Sb - WalkMaxMsData) / (JogFullMsData - WalkMaxMsData), 0.f, 1.f);
		WWalk = 1.f - WJog;
	}
	const float Moving = FMath::Clamp(Sb / 0.35f, 0.f, 1.f);         // below 0.35 m/s the idle blends in
	float TurnW = FMath::Abs(TurnS) * (1.f - Moving);          // stepping in place while turning
	// W12 MOTION: the in-place stepping clip (a side-step walk) came in as fast as the body slowed below 0.35 m/s while still
	// turning (end of a U-turn): ~0.1 weight per frame of a clip with the arms out -> 9 cm hand pops. Its weight now follows
	// with a time constant (anim.turnStepTauS, 0 = old).
	if (const float StepTau = BRBodyPhysCfg().TurnStepTauS; StepTau > 0.f)
	{
		TurnWS += (TurnW - TurnWS) * (1.f - FMath::Exp(-Dt / StepTau));
		TurnW = TurnWS;
	}
	else
	{
		TurnWS = TurnW;
	}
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
	// W11 MOTION: natural cadence (stride warping). The UE5 mannequin walk / jog clips are long-striding (walk ~2.8 m/s, jog
	// ~5.3 m/s on these bodies), so a speed-matched 1.35 m/s walk played them at ~0.5x: half-speed legs and arms with ~1 m
	// steps (W11 probe: 1.2-1.3 steps/s; people walk 1.35 m/s at ~1.85 steps/s with ~0.72 m steps). The clip now plays at the
	// cadence a person uses at this speed and the feet are pulled toward the pelvis along the motion (leg IK in the proxy,
	// StrideScale) so the planted foot still moves exactly with the ground: no sliding, natural step length and rhythm.
	// Cadence (steps/s) = a + b * speed: walking 1.0 + 0.62 v (0.8 m/s 1.5, 1.35 m/s 1.84, 1.8 m/s 2.1 steps/s: Grieve & Gear
	// 1966 / Kirtley 1985 normative walking data), running 2.2 + 0.15 v (3.6 m/s 2.74 steps/s: Cavanagh & Kram 1989).
	Out.StrideScale = 1.f;
	Out.StrideW = 0.f;
	{
		const FBRBodyPhysCfg& Mc = BRBodyPhysCfg();
		if (W11On(Mc.bStride) && S > 0.05f && Moving > 0.01f)
		{
			auto Steps = [&](UAnimSequence* A) { return A ? static_cast<float>(BRClipSteps(A, Out.MeshKey)) : 0.f; };
			const float Nw = F0 * Steps(W0) + F1 * Steps(W1);
			const float Nj = J0 ? F0 * Steps(J0) + F1 * Steps(J1) : Nw;
			const float Nsteps = FMath::Lerp(Nw, Nj, WJog);
			if (Nsteps >= 1.5f)
			{
				const float WalkCad = Mc.CadWalkA + Mc.CadWalkB * S;
				const float Cad = S < Mc.CadRunFromMs ? WalkCad : FMath::Max(Mc.CadWalkA + Mc.CadWalkB * Mc.CadRunFromMs, Mc.CadRunA + Mc.CadRunB * S);
				const float LoopsOld = S * 100.f / Cycle;              // loops / s of the speed-matched clip
				const float LoopsNew = Cad / Nsteps;                    // loops / s at the natural cadence
				const float Sc = FMath::Clamp(LoopsOld / FMath::Max(1e-3f, LoopsNew), Mc.StrideMinScale, Mc.StrideMaxScale);
				DPhase = Dt * LoopsOld / Sc;                            // the planted foot (clip speed x rate x scale) = ground speed
				Out.StrideScale = Sc;
				Out.StrideW = Moving;
				Out.MoveDirDeg = FMath::RadiansToDegrees(FMath::Atan2(DirS.Y, DirS.X));
			}
		}
	}
	// W11 MOTION: gait cycles per loop of a clip (steps / 2): the walk loops hold 2 cycles, the jog and backward walk
	// clips 3, so one normalized loop phase shared by all of them put the walk's left plant against the jog's right
	// swing (walk <-> jog crossfades, backward diagonals: the feet shuffled / slid). The shared phase is now counted in gait
	// cycles (GaitCyc) and each clip maps it into its own loop.
	auto Cycles = [&](UAnimSequence* A) { const int32 N = A ? BRClipSteps(A, Out.MeshKey) : 0; return N >= 2 ? 0.5f * N : 0.f; };
	const float NcBlend = FMath::Lerp(F0 * Cycles(W0) + F1 * Cycles(W1), J0 ? F0 * Cycles(J0) + F1 * Cycles(J1) : F0 * Cycles(W0) + F1 * Cycles(W1), WJog);
	float DCyc = NcBlend > 0.f ? DPhase * NcBlend : 0.f;
	// turning in place: the feet step on a ~18 cm radius
	UAnimSequence* TurnClip = WalkClips[TurnS >= 0.f ? 2 : 6].Get();
	if (TurnW > 0.01f && TurnClip)
	{
		const float TurnCycle = FMath::Max(20.f, ClipCms(TurnClip, false) * Len(TurnClip));
		const float DTurn = Dt * FMath::Abs(YawRateIn) * (PI / 180.f) * 18.f / TurnCycle;
		DPhase = FMath::Max(DPhase, DTurn);
		DCyc = FMath::Max(DCyc, DTurn * Cycles(TurnClip));
	}
	Phase = FMath::Frac(Phase + DPhase);
	GaitCyc = FMath::Fmod(GaitCyc + static_cast<double>(DCyc), 840.0);
	GaitCycDbg = GaitCyc;   // W12 MOTION probe   // 840 = a multiple of every cycle count (2, 2.5, 3, 3.5, 4 ...)
	const float LocoW = FMath::Max(Moving, TurnW);
	const float RefPlant = WalkClips[0].Get() ? BRClipPlant(WalkClips[0].Get(), Out.MeshKey) : -1.f;
	const float RefCyc = Cycles(WalkClips[0].Get());
	const bool bAlign = RefPlant >= 0.f && RefCyc > 0.f && NcBlend > 0.f && W11On(BRBodyPhysCfg().bPhaseAlign);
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
		float Ph = Phase;
		if (bAlign)
		{
			// W11 MOTION: every clip's left mid-stance lands on the forward walk's (UE sync-marker style) and the shared phase
			// is in gait cycles: the 8-direction / walk-jog blend no longer mixes a planted foot with a swinging one
			const float Pc = BRClipPlant(X.A, Out.MeshKey);
			const float Nc = Cycles(X.A);
			if (Pc >= 0.f && Nc > 0.f)
			{
				const double U = FMath::Fmod(GaitCyc + FMath::Frac(Pc * Nc) - FMath::Frac(RefPlant * RefCyc) + Nc * 10.0, static_cast<double>(Nc));
				Ph = static_cast<float>(U / Nc);
			}
		}
		L.T = Ph * Len(X.A);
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
		IntentV = FBRPoseIntent();   // W11 MOTION: spring velocities
		Out.P = IntentS;
		return;
	}
	// W11 MOTION: the pose channels follow their targets with a critically damped spring (velocity starts at zero) instead of
	// a first-order lag, whose speed jumps from 0 to its maximum in the first frame: a gesture / cower / surrender weight
	// that switched on moved a hand up to ~15-30 cm in that first frame (W11 probe pops at the cower -> calm switch).
	// reactions.json anim.intentSpring false (or br.human.W11Motion 0) = the old lag. Velocities live in IntentV (same layout).
	const bool bSpring = W11On(BRBodyPhysCfg().bIntentSpring);
	auto Sm = [&](float& X, float Tg)
	{
		const float Tau = Tg > X ? RaiseTau : LowerTau;
		if (!bSpring)
		{
			X += (Tg - X) * Exp01(Dt, Tau);
			return;
		}
		float& Vx = *reinterpret_cast<float*>(reinterpret_cast<uint8*>(&IntentV) + (reinterpret_cast<uint8*>(&X) - reinterpret_cast<uint8*>(&IntentS)));
		FMath::CriticallyDampedSmoothing(X, Vx, Tg, 0.f, FMath::Min(Dt, 0.1f), Tau);
		if (X < 0.f || X > 1.f)
		{
			X = FMath::Clamp(X, 0.f, 1.f);
			Vx = 0.f;
		}
	};
	FBRPoseIntent& S = IntentS;
	const FBRPoseIntent& I = IntentIn;
	Sm(S.Surrender, I.Surrender); Sm(S.HandsHigh, I.HandsHigh); Sm(S.Plead, I.Plead); Sm(S.Protect, I.Protect); Sm(S.Cower, I.Cower);
	Sm(S.Crouch, I.Crouch); Sm(S.Hunch, I.Hunch); Sm(S.Freeze, I.Freeze); Sm(S.Tremble, I.Tremble); Sm(S.Breath, I.Breath);
	Sm(S.Talk, I.Talk); Sm(S.Look, I.Look); Sm(S.LookAway, I.LookAway); Sm(S.Limp, I.Limp);
	// W13 HOSTILE: armed / held-item channels (all 0 for ordinary humans). The weapon channels use their own fast time
	// constant (a draw finishes in 0.25-0.8 s: the brain's 0.22 / 0.8 s pose lag would still be lifting the gun when the
	// shot comes); the body channels (kneel, prone, blade) are slower.
	if (I.HeldKind != 0 || S.HeldKind != 0 || I.Kneel > 0.f || S.Kneel > 0.f || I.Prone > 0.f || S.Prone > 0.f || I.Blade > 0.f || S.Blade > 0.f || I.Waist > 0.f || S.Waist > 0.f ||
	    I.Reach > 0.f || S.Reach > 0.f)
	{
		const float SaveR = RaiseTau, SaveL = LowerTau;
		RaiseTau = I.HeldTauS > 0.f ? I.HeldTauS : 0.08f;
		LowerTau = FMath::Max(RaiseTau, 0.16f);
		Sm(S.GunAim, I.GunAim); Sm(S.GunLow, I.GunLow); Sm(S.GunSide, I.GunSide); Sm(S.Waist, I.Waist);
		RaiseTau = 0.22f;
		LowerTau = 0.3f;
		Sm(S.GunSlung, I.GunSlung); Sm(S.PhoneUp, I.PhoneUp); Sm(S.PhoneEar, I.PhoneEar); Sm(S.CameraEye, I.CameraEye); Sm(S.RadioMouth, I.RadioMouth);
		Sm(S.ItemHold, I.ItemHold); Sm(S.Settle, I.Settle); Sm(S.Reach, I.Reach);
		RaiseTau = 0.35f;
		LowerTau = 0.45f;
		Sm(S.Blade, I.Blade); Sm(S.Kneel, I.Kneel); Sm(S.Prone, I.Prone);
		RaiseTau = SaveR;
		LowerTau = SaveL;
		S.HeldKind = I.HeldKind;
		S.HeldTauS = I.HeldTauS;
		if (!I.AimWorld.IsNearlyZero())
		{
			AimS = AimS.IsNearlyZero() ? I.AimWorld : AimS + (I.AimWorld - AimS) * Exp01(Dt, 0.05f);
		}
		S.AimWorld = AimS;
	}
	for (int32 g = 0; g < 4; ++g) Sm(S.Gesture[g], I.Gesture[g]);
	S.GestureSide = I.GestureSide;
	// W11 MOTION: gesture weights per arm (the side is part of the target, so a side change blends instead of swapping hands)
	S.bGestureArm = W11On(BRBodyPhysCfg().bGestureArm);
	for (int32 g = 0; g < 4; ++g)
	{
		for (int32 a = 0; a < 2; ++a)
		{
			const bool bThisArm = g < 2 || ((a == 0) == (I.GestureSide < 0));
			Sm(S.GestureArm[g][a], bThisArm ? I.Gesture[g] : 0.f);
		}
	}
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
	const float BreathRate = FMath::Lerp(0.21f + 0.08f * Seed, 0.58f + 0.15f * Seed, S.Breath);
	const float BreathDrift = 1.f + 0.055f * FMath::Sin(LifeT * 0.73f + Seed * 6.28f);
	BreathPh = FMath::Fmod(BreathPh + Dt * 2.f * PI * BreathRate * BreathDrift, 2.f * PI * 100.f);
	TalkPh = FMath::Fmod(TalkPh + Dt * 2.f * PI * 2.1f * FMath::Max(0.2f, S.Talk), 2.f * PI * 100.f);
	const USkeletalMeshComponent* C = GetSkelMeshComponent();
	const FTransform Cx = C ? C->GetComponentTransform() : FTransform::Identity;
	Out.P = S;
	Out.LookCS = LookS.IsNearlyZero() ? FVector::ZeroVector : Cx.InverseTransformPosition(LookS);
	Out.ThreatCS = I.ThreatWorld.IsNearlyZero() ? FVector::ZeroVector : Cx.InverseTransformPosition(I.ThreatWorld);
	// W13 HOSTILE: aim point + held-item tuning
	Out.AimCS = S.AimWorld.IsNearlyZero() ? FVector::ZeroVector : Cx.InverseTransformPosition(S.AimWorld);
	Out.HstPistolReach = HeldTuning.PistolReach;
	Out.HstSightDropCm = HeldTuning.SightDropCm;
	Out.HstShoulderFwdCm = HeldTuning.ShoulderFwdCm;
	Out.HstCheekDropCm = HeldTuning.CheekDropCm;
	Out.HstBladeYawDeg = HeldTuning.BladeYawDeg;
	Out.HstLowPitchDeg = HeldTuning.LowPitchDeg;
	Out.HstKneelDrop = HeldTuning.KneelDrop;
	Out.HstProneLiftDeg = HeldTuning.ProneLiftDeg;
	Out.HstGripCm = HeldTuning.GripCm;
	Out.HstTiltDeg = HeldTuning.TiltDeg;
	Out.HstSupportFwdCm = HeldTuning.SupportFwdCm;
	Out.HstStockCm = HeldTuning.StockCm;
	Out.HstBoreUpCm = HeldTuning.BoreUpCm;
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
	{
		// W11 MOTION: per-mesh retarget correction switch (cvar wins over the data)
		const int32 Cv = BRHumanAnimLocal::CVarMeshFix.GetValueOnGameThread();
		Out.bMeshFix = Cv >= 0 ? Cv != 0 : BRHumanAnimLocal::W11On(BRBodyPhysCfg().bMeshRetarget);
		Out.bLookFade = BRHumanAnimLocal::W11On(BRBodyPhysCfg().bLookFade);
		Out.LookRateDegS = BRBodyPhysCfg().LookRateDegS;
		Out.bLegIkStable = BRHumanAnimLocal::W11On(BRBodyPhysCfg().bLegIkStable);
		const FBRBodyPhysCfg& Ac = BRBodyPhysCfg();   // W12 MOTION: relaxed idle arms
		Out.ArmRelaxW = BRMotionFrozen() ? 0.f : FMath::Clamp(Ac.ArmRelaxW, 0.f, 1.f);
		Out.ArmRelaxAbdDeg = Ac.ArmRelaxAbdDeg;
		Out.ArmRelaxMaxDeg = Ac.ArmRelaxMaxDeg;
		Out.ArmRelaxElbowDeg = Ac.ArmRelaxElbowDeg;
		Out.ArmRelaxSwingDeg = Ac.ArmRelaxSwingDeg;
		Out.PoleRateDegS = BRMotionFrozen() ? 0.f : Ac.PoleRateDegS;
	}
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
	float TotalReaction = 0.f;
	for (int32 i = 0; i < NumReact; ++i)
	{
		Out.React[i].Clip = Reacts[i].Clip;
		Out.React[i].T = Reacts[i].T;
		Out.React[i].W = Reacts[i].Weight();
		TotalReaction += Out.React[i].W;
	}
	// Additive clips share the same spine. Bound overlapping deltas on a burst.
	if (TotalReaction > 1.2f)
	{
		for (int32 i = 0; i < NumReact; ++i)
		{
			Out.React[i].W *= 1.2f / TotalReaction;
		}
	}
	if (DeathClip.IsValid())
	{
		DeathT += Dt * DeathRate;
		DeathW = FMath::FInterpConstantTo(DeathW, DeathWTarget, Dt, DeathWRate);
	}
	Out.Death = DeathClip;
	Out.DeathT = DeathT;
	Out.DeathW = DeathW;
	LastLocoW = Out.LocoW;
	LastNumLoco = Out.NumLoco;
	if (BRHumanAnimLocal::CVarLocoDbg.GetValueOnGameThread() != 0)   // W12 MOTION probe: per-clip times
	{
		LastLocoDbg.Reset();
		for (int32 i = 0; i < Out.NumLoco; ++i)
		{
			const UAnimSequence* A = Out.Loco[i].Clip.Get();
			FString Nm = A ? A->GetName() : TEXT("?");
			Nm.RemoveFromStart(TEXT("MF_Unarmed_"));
			Nm.RemoveFromStart(TEXT("MM_"));
			LastLocoDbg += FString::Printf(TEXT(" %s@%.3f/%.2fw%.2f"), *Nm, Out.Loco[i].T, A ? A->GetPlayLength() : 0.f, Out.Loco[i].W);
		}
	}
}

FString UBRHumanAnimInstance::DebugState() const
{
	const FBRPoseIntent& S = IntentS;
	const USkeletalMeshComponent* C = GetSkelMeshComponent();
	const FVector L = (C && !LookS.IsNearlyZero()) ? C->GetComponentTransform().InverseTransformPosition(LookS) : FVector::ZeroVector;
	return FString::Printf(TEXT("spd %.2f turn %.2f yawr %.0f ph %.3f locoW %.2f n %d shift %.2f crouch %.2f g %.2f/%.2f/%.2f/%.2f side %d ga %.2f %.2f %.2f %.2f %.2f %.2f %.2f %.2f look %.2f at %.0f %.0f %.0f sur %.2f cow %.2f react %d death %.2f"),
	                       SpeedS, TurnS, YawRateIn, Phase, LastLocoW, LastNumLoco, S.WeightShift, S.Crouch, S.Gesture[0], S.Gesture[1], S.Gesture[2], S.Gesture[3], S.GestureSide,
	                       S.GestureArm[0][0], S.GestureArm[0][1], S.GestureArm[1][0], S.GestureArm[1][1], S.GestureArm[2][0], S.GestureArm[2][1], S.GestureArm[3][0], S.GestureArm[3][1],
	                       S.Look, L.X, L.Y, L.Z, S.Surrender, S.Cower, NumReact, DeathW) +
	       (LastLocoDbg.IsEmpty() ? FString() : FString::Printf(TEXT(" gc %.3f |"), GaitCycDbg) + LastLocoDbg);
}
