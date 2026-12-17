#include "Weapon/BRArmsComponent.h"
#include "Perf/BRPerfLoad.h"   // W11 STUTTER: no FlushAsyncLoading for assets that do not exist

#include "AnimationRuntime.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/IConsoleManager.h"
#include "Modules/ModuleManager.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRViewmodelComponent.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRArms, Log, All);

struct FBRFingerPoseRow
{
	const TCHAR* Name;
	float A[5][5];
};
#include "Weapon/BRFingerPoses.inl"

namespace
{
const TCHAR* GArmsMesh = TEXT("/Game/Imported/Arms/fp_arms_mesh/SkeletalMeshes/fp_arms_mesh.fp_arms_mesh");
// round 4 (HC-VIEWMODEL): hero arms (blender/arms_hero: tactical gloves, sleeves; SAME skeleton / bone names) — the first
// skeletal mesh found under /Game/BRWeapons/ArmsHero (recursive). br.vm.Arms 0 = legacy arms (A/B, next InitArms).
TAutoConsoleVariable<int32> CVarHeroArms(TEXT("br.vm.Arms"), 1, TEXT("1 = hero arms from /Game/BRWeapons/ArmsHero (if present), 0 = legacy fp_arms_mesh"));
USkeletalMesh* FindHeroArms()
{
	if (CVarHeroArms.GetValueOnGameThread() == 0)
	{
		return nullptr;
	}
	// W12 STUTTER: this ran on every arms init (gun / katana draw): GetAssetsByPath also walks every loaded object in the editor
	// -game = 265 ms in the katana-draw frame (Insights). The found mesh is remembered (the engine keeps it while the arms use
	// it); the query is on-disk + skeletal meshes only. br.vm.ArmsQueryCache 0 = the old query every time.
	static IConsoleVariable* GArmsCacheCVar = IConsoleManager::Get().RegisterConsoleVariable(TEXT("br.vm.ArmsQueryCache"), 1,
		TEXT("W12 STUTTER: 1 = the hero arms mesh is found once (on-disk registry query, cached); 0 = the old in-memory query on every arms init."), ECVF_Default);
	static TWeakObjectPtr<USkeletalMesh> GHeroArms;
	const bool bCache = GArmsCacheCVar && GArmsCacheCVar->GetInt() != 0;
	if (bCache && GHeroArms.IsValid())
	{
		return GHeroArms.Get();
	}
	FAssetRegistryModule& Arm = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
	const FString Dir = TEXT("/Game/BRWeapons/ArmsHero");
	TArray<FAssetData> Assets;
	if (bCache)
	{
		FARFilter Filter;
		Filter.PackagePaths.Add(FName(*Dir));
		Filter.bRecursivePaths = true;
		Filter.ClassPaths.Add(USkeletalMesh::StaticClass()->GetClassPathName());
		Filter.bIncludeOnlyOnDiskAssets = true;
		Arm.Get().GetAssets(Filter, Assets);
		if (Assets.Num() == 0)
		{
			Arm.Get().ScanPathsSynchronous({Dir}, false);
			Arm.Get().GetAssets(Filter, Assets);
		}
	}
	else
	{
		Arm.Get().GetAssetsByPath(FName(*Dir), Assets, true);
	}
	if (Assets.Num() == 0)
	{
		Arm.Get().ScanPathsSynchronous({Dir}, false);
		Arm.Get().GetAssetsByPath(FName(*Dir), Assets, true);
	}
	Assets.Sort([](const FAssetData& A, const FAssetData& B) { return A.PackageName.LexicalLess(B.PackageName); });
	for (const FAssetData& A : Assets)
	{
		if (A.AssetClassPath == USkeletalMesh::StaticClass()->GetClassPathName())
		{
			if (USkeletalMesh* M = Cast<USkeletalMesh>(A.GetAsset()))
			{
				GHeroArms = M;   // W12 STUTTER
				return M;
			}
		}
	}
	return nullptr;
}
// rig_info.json (metres -> cm)
float GPalmDepth = 2.296f;   // round 4: hero arms (padded glove) 2.378 (ue_assets_arms/rig_info.json), set in InitArms
constexpr float GPalmAlong = 0.55f;
const float GTriggerPull[3] = {8.0f, 14.0f, 6.0f};
TAutoConsoleVariable<float> CVarWristAlign(TEXT("br.vm.WristAlign"), 0.8f, TEXT("W2 BODY: 0..1 elbow chosen so the forearm continues the hand's axis (straight wrist) vs the gun's pole table."));
TAutoConsoleVariable<int32> CVarPalmContact(TEXT("br.vm.PalmContact"), 1, TEXT("W2 BODY: home holds moved along the palm normal onto the gun surface (no gap / no palm inside the gun)."));
TAutoConsoleVariable<int32> CVarTriggerIk(TEXT("br.vm.TriggerIk"), 1, TEXT("W2 BODY: index finger solved onto the trigger blade in the trigger pose."));
constexpr float GFingerBlend = 14.0f;   // 1/s
const TCHAR* GFingerNames[5] = {TEXT("thumb"), TEXT("index"), TEXT("middle"), TEXT("ring"), TEXT("pinky")};

FQuat Frame(const FVector& X, const FVector& Z)
{
	return FRotationMatrix::MakeFromXZ(X, Z).ToQuat();
}

FVector Perp(const FVector& V, const FVector& Axis)
{
	return (V - Axis * FVector::DotProduct(V, Axis)).GetSafeNormal();
}

/** Godot skeleton-space vector -> UE arms component space (glTF bake: (x, y, z) -> (x, z, y), a reflection). */
FVector G2U(const FVector& G) { return FVector(G.X, G.Z, G.Y); }

const FBRFingerPoseRow* FindRow(const FString& Name)
{
	for (const FBRFingerPoseRow& Row : GBRFingerPoses)
	{
		if (Name == Row.Name)
		{
			return &Row;
		}
	}
	return nullptr;
}
}

UBRArmsComponent::UBRArmsComponent()
{
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	CastShadow = false;
	bReceivesDecals = false;
	FirstPersonPrimitiveType = EFirstPersonPrimitiveType::FirstPerson;
	LightingChannels.bChannel0 = true;
	LightingChannels.bChannel1 = true;   // round 3: viewmodel fill / rim lights
}

bool UBRArmsComponent::GetPreset(FName Pose, FName GunId, float Out[5][5])
{
	const FBRFingerPoseRow* Base = FindRow(Pose.ToString());
	if (!Base)
	{
		Base = FindRow(TEXT("relaxed"));
		if (!Base)
		{
			return false;
		}
	}
	FMemory::Memcpy(Out, Base->A, sizeof(float) * 25);
	if (!GunId.IsNone())
	{
		if (const FBRFingerPoseRow* Ov = FindRow(GunId.ToString() + TEXT("/") + Pose.ToString()))
		{
			for (int32 F = 0; F < 5; ++F)
			{
				if (Ov->A[F][0] < 1e8f)
				{
					FMemory::Memcpy(Out[F], Ov->A[F], sizeof(float) * 5);
				}
			}
		}
	}
	// W2 BODY: Config/BRData/body.json "fingers" ("<pose>" then "<gun>/<pose>"), hot-reloaded
	BRWeapon::FindFingerOverride(Pose.ToString(), Out);
	if (!GunId.IsNone())
	{
		BRWeapon::FindFingerOverride(GunId.ToString() + TEXT("/") + Pose.ToString(), Out);
	}
	return true;
}

UBRArmsComponent::FBone UBRArmsComponent::MakeBone(const FString& Name) const
{
	FBone B;
	B.Name = FName(*Name);
	const USkinnedAsset* Asset = GetSkinnedAsset();
	if (Asset)
	{
		const FReferenceSkeleton& Ref = Asset->GetRefSkeleton();
		B.Index = Ref.FindBoneIndex(B.Name);
		if (B.Index != INDEX_NONE)
		{
			B.Bind = FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, B.Index);
			B.Parent = Ref.GetParentIndex(B.Index);
			const FTransform ParentBind = B.Parent != INDEX_NONE ? FAnimationRuntime::GetComponentSpaceTransformRefPose(Ref, B.Parent) : FTransform::Identity;
			B.Local = B.Bind.GetRelativeTransform(ParentBind);
		}
	}
	return B;
}

bool UBRArmsComponent::InitSide(FSide& S, const TCHAR* Suffix, float Sgn)
{
	S.Upper = MakeBone(FString::Printf(TEXT("upperarm_%s"), Suffix));
	S.Lower = MakeBone(FString::Printf(TEXT("lowerarm_%s"), Suffix));
	S.Twist = MakeBone(FString::Printf(TEXT("forearm_twist_%s"), Suffix));
	S.Hand = MakeBone(FString::Printf(TEXT("hand_%s"), Suffix));
	if (S.Upper.Index == INDEX_NONE || S.Lower.Index == INDEX_NONE || S.Hand.Index == INDEX_NONE)
	{
		return false;
	}
	S.UpperLen = FVector::Dist(S.Upper.Bind.GetLocation(), S.Lower.Bind.GetLocation());
	S.LowerLen = FVector::Dist(S.Lower.Bind.GetLocation(), S.Hand.Bind.GetLocation());
	const FVector Up = FVector::UpVector;   // Godot +Y (T-pose: palms down)
	for (int32 F = 0; F < 5; ++F)
	{
		for (int32 J = 0; J < 3; ++J)
		{
			S.Fingers[F][J] = MakeBone(FString::Printf(TEXT("%s_0%d_%s"), GFingerNames[F], J + 1, Suffix));
		}
		for (int32 J = 0; J < 3; ++J)
		{
			FBone& B = S.Fingers[F][J];
			if (B.Index == INDEX_NONE)
			{
				continue;
			}
			// bone direction: toward the next joint (03: continue the 02 -> 03 direction)
			FVector D;
			if (J < 2 && S.Fingers[F][J + 1].Index != INDEX_NONE)
			{
				D = (S.Fingers[F][J + 1].Bind.GetLocation() - B.Bind.GetLocation()).GetSafeNormal();
			}
			else if (J > 0 && S.Fingers[F][J - 1].Index != INDEX_NONE)
			{
				D = (B.Bind.GetLocation() - S.Fingers[F][J - 1].Bind.GetLocation()).GetSafeNormal();
			}
			else
			{
				D = (B.Bind.GetLocation() - S.Hand.Bind.GetLocation()).GetSafeNormal();
			}
			// fp_arms.gd: flex = dorsal x d (Godot); in the mirrored UE space a +theta Godot rotation about it is +theta about
			// (dorsal_UE x d_UE). Spread: +theta about up*sgn (Godot) == -theta about up*sgn (UE) -> store the negated axis.
			const FVector Dorsal = F == 0 ? G2U(FVector(0.25f * Sgn, 0.55f, -0.8f)).GetSafeNormal() : Up;
			const FVector Flex = FVector::CrossProduct(Dorsal, D).GetSafeNormal();
			B.FlexAxis = B.Bind.GetRotation().UnrotateVector(Flex);
			B.SpreadAxis = B.Bind.GetRotation().UnrotateVector(-Up * Sgn);
			if (F == 0 && J == 0)
			{
				// thumb_01: inplane (Godot up * -sgn, pure), palmar (Godot up x td, cross), roll (Godot td * -sgn, pure)
				S.ThumbInPlane = B.Bind.GetRotation().UnrotateVector(Up * Sgn);
				S.ThumbPalmar = B.Bind.GetRotation().UnrotateVector(FVector::CrossProduct(Up, D).GetSafeNormal());
				S.ThumbRoll = B.Bind.GetRotation().UnrotateVector(D * Sgn);
			}
		}
	}
	// palm frame (fp_arms.gd _palm_off): 55 % from the wrist to middle_01, palm depth below the hand plane
	const FBone Mid = S.Fingers[2][0];
	const FVector W = S.Hand.Bind.GetLocation();
	const FVector M = Mid.Index != INDEX_NONE ? Mid.Bind.GetLocation() : W + (W - S.Lower.Bind.GetLocation()).GetSafeNormal() * 9.0;
	const FVector Fwd = (M - W).GetSafeNormal();
	const FVector Y = Perp(Up, Fwd);
	const FVector Pc = W + (M - W) * GPalmAlong - Y * GPalmDepth;
	const FTransform PalmBind(Frame(Fwd, Y), Pc);
	S.PalmOff = PalmBind.GetRelativeTransform(S.Hand.Bind);
	S.ForearmInPalm = PalmBind.GetRotation().UnrotateVector((W - S.Lower.Bind.GetLocation()).GetSafeNormal());
	UE_LOG(LogBRArms, Log, TEXT("arms %s: upper %.1f cm lower %.1f cm, palm off %s"), Suffix, S.UpperLen, S.LowerLen, *S.PalmOff.ToString());
	return true;
}

bool UBRArmsComponent::InitArms()
{
	USkeletalMesh* Mesh = FindHeroArms();
	const bool bHero = Mesh != nullptr;
	GPalmDepth = bHero ? 2.378f : 2.296f;
	if (!Mesh)
	{
		Mesh = LoadObject<USkeletalMesh>(nullptr, GArmsMesh, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Mesh)
	{
		UE_LOG(LogBRArms, Warning, TEXT("arms mesh %s not found"), GArmsMesh);
		return false;
	}
	SetSkinnedAssetAndUpdate(Mesh, true);
	// Godot: FPArms sits on the camera with an identity transform; the glTF bake (x, z, y)*100 makes that yaw +90 here
	SetRelativeLocationAndRotation(FVector::ZeroVector, FRotator(0.0, 90.0, 0.0));
	for (int32 I = 0; I < Mesh->GetMaterials().Num(); ++I)
	{
		const FSkeletalMaterial& Sm = Mesh->GetMaterials()[I];
		const FString Slot = Sm.MaterialSlotName.ToString();
		const FString Src = Sm.MaterialInterface ? Sm.MaterialInterface->GetName() : Slot;
		// round 4: hero arms MIs (MI_ArmsHero_<slot>) first; round 2: dedicated arms masters (skeletal usage), then the gun
		// master MIs (watch parts)
		// W11 STUTTER: BRPerfLoad::LoadIfExists = LoadObject without the FlushAsyncLoading of a name that does not exist
		UMaterialInterface* Mi = bHero ? BRPerfLoad::LoadIfExists<UMaterialInterface>(FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_ArmsHero_%s.MI_ArmsHero_%s"), *Src, *Src)) : nullptr;
		if (!Mi)
		{
			Mi = BRPerfLoad::LoadIfExists<UMaterialInterface>(FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_Arms_%s.MI_Arms_%s"), *Src, *Src));
		}
		if (!Mi)
		{
			Mi = BRPerfLoad::LoadIfExists<UMaterialInterface>(FString::Printf(TEXT("/Game/BRWeapons/Materials/MI_Gun_%s.MI_Gun_%s"), *Src, *Src));
		}
		if (Mi)
		{
			SetMaterial(I, Mi);
		}
	}
	bReady = InitSide(R, TEXT("r"), 1.0f) && InitSide(L, TEXT("l"), -1.0f);
	if (bReady && bWorldShadowTwin && !ShadowTwin && GetWorld() && GetWorld()->IsGameWorld() && FirstPersonPrimitiveType == EFirstPersonPrimitiveType::FirstPerson)
	{
		ShadowTwin = NewObject<USkeletalMeshComponent>(GetOwner() ? static_cast<UObject*>(GetOwner()) : static_cast<UObject*>(this), TEXT("ArmsShadowTwin"));
		ShadowTwin->SetupAttachment(GetAttachParent());
		ShadowTwin->SetRelativeTransform(GetRelativeTransform());
		ShadowTwin->SetSkinnedAssetAndUpdate(Mesh, true);
		for (int32 I = 0; I < GetNumMaterials(); ++I)
		{
			ShadowTwin->SetMaterial(I, GetMaterial(I));
		}
		ShadowTwin->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		ShadowTwin->SetCastShadow(true);
		ShadowTwin->bCastDynamicShadow = true;
		ShadowTwin->bReceivesDecals = false;
		ShadowTwin->FirstPersonPrimitiveType = EFirstPersonPrimitiveType::WorldSpaceRepresentation;
		ShadowTwin->RegisterComponent();
		ShadowTwin->SetLeaderPoseComponent(this);   // follows the solved pose bone for bone
	}
	return bReady;
}

void UBRArmsComponent::SetFirstPersonRendering(bool bOn)
{
	FirstPersonPrimitiveType = bOn ? EFirstPersonPrimitiveType::FirstPerson : EFirstPersonPrimitiveType::None;
	MarkRenderStateDirty();
	if (ShadowTwin)
	{
		ShadowTwin->SetVisibility(bOn);
	}
}

void UBRArmsComponent::SetCs(const FBone& B, const FTransform& T)
{
	if (B.Index != INDEX_NONE)
	{
		SetBoneTransformByName(B.Name, T, EBoneSpaces::ComponentSpace);
	}
}

FTransform UBRArmsComponent::GetSolvedPalm(bool bRight) const
{
	return (bRight ? R : L).SolvedPalmCs * GetRelativeTransform();
}

void UBRArmsComponent::SolveArm(FSide& S, const FVector& ShoulderCs, const FTransform& PalmCs, const FVector& PoleCs)
{
	const FTransform HandCs = S.PalmOff.Inverse() * PalmCs;
	const FVector W = HandCs.GetLocation();
	const FVector F1 = PalmCs.GetUnitAxis(EAxis::X);
	const FVector B1 = PalmCs.GetUnitAxis(EAxis::Z);
	const float A = S.UpperLen, Bl = S.LowerLen;
	FVector Sh = ShoulderCs;
	FVector V = W - Sh;
	float D = V.Size();
	const float MaxD = 0.985f * (A + Bl);
	if (D > MaxD)
	{
		Sh = W - V.GetSafeNormal() * MaxD;   // the shoulder follows the gun (stock mounted / arm extended)
		V = W - Sh;
		D = MaxD;
	}
	D = FMath::Max(D, FMath::Abs(A - Bl) + 1.0f);
	const FVector Dir = V.GetSafeNormal();
	const float CosA = FMath::Clamp((A * A + D * D - Bl * Bl) / (2.0f * A * D), -1.0f, 1.0f);
	FVector PoleDir = Perp(PoleCs, Dir);
	// W2 BODY: wrist-aware elbow. Of all elbow positions on the IK circle, prefer the one whose forearm continues the
	// hand's own axis (no broken wrist): desired elbow = wrist - (forearm direction the palm implies) * forearm length.
	{
		const float K = BRWeapon::LegacyGrip() ? 0.0f : FMath::Clamp(CVarWristAlign.GetValueOnGameThread(), 0.0f, 1.0f);
		const FVector Fa = PalmCs.GetRotation().RotateVector(S.ForearmInPalm);
		const FVector Want = Perp((W - Fa * Bl) - Sh, Dir);
		if (K > 0.0f && !Want.IsNearlyZero() && !PoleDir.IsNearlyZero())
		{
			// stay on the data pole's side (elbows never flip up through the gun)
			const FVector Mix = (PoleDir * (1.0f - K) + Want * K).GetSafeNormal();
			PoleDir = FVector::DotProduct(Want, PoleDir) > -0.3f && !Mix.IsNearlyZero() ? Mix : PoleDir;
		}
	}
	if (PoleDir.IsNearlyZero())
	{
		PoleDir = Perp(-FVector::UpVector, Dir);
	}
	const FVector E = Sh + Dir * (A * CosA) + PoleDir * (A * FMath::Sqrt(1.0f - CosA * CosA));

	const FVector CamFwdCs = GetRelativeTransform().InverseTransformVectorNoScale(FVector::ForwardVector);
	const FVector U0 = (S.Lower.Bind.GetLocation() - S.Upper.Bind.GetLocation()).GetSafeNormal();
	const FVector In0 = Perp(CamFwdCs, U0);
	const FVector U1 = (E - Sh).GetSafeNormal();
	FVector In1 = Perp(W - Sh, U1);
	if (In1.IsNearlyZero())
	{
		In1 = Perp(-PoleDir, U1);
	}
	const FQuat QUp = Frame(U1, In1) * Frame(U0, In0).Inverse();
	SetCs(S.Upper, FTransform(QUp * S.Upper.Bind.GetRotation(), Sh));
	// lower arm: half of the forearm roll toward the hand's back, the twist bone takes all of it
	const FVector L0 = (S.Hand.Bind.GetLocation() - S.Lower.Bind.GetLocation()).GetSafeNormal();
	const FVector Up0 = Perp(FVector::UpVector, L0);
	const FVector L1 = (W - E).GetSafeNormal();
	const FVector Carry = Perp(QUp.RotateVector(Up0), L1);
	const FVector Bh = Perp(B1 + F1 * 0.0f, L1);
	FVector Mid = (Carry + Bh).GetSafeNormal();
	if (Mid.IsNearlyZero())
	{
		Mid = Bh;
	}
	const FQuat QLo = Frame(L1, Mid) * Frame(L0, Up0).Inverse();
	SetCs(S.Lower, FTransform(QLo * S.Lower.Bind.GetRotation(), E));
	if (S.Twist.Index != INDEX_NONE)
	{
		const float Ratio = FVector::Dist(S.Twist.Bind.GetLocation(), S.Lower.Bind.GetLocation()) / FMath::Max(1.0f, S.LowerLen);
		const FQuat QTw = Frame(L1, Bh) * Frame(L0, Up0).Inverse();
		SetCs(S.Twist, FTransform(QTw * S.Twist.Bind.GetRotation(), E + (W - E) * Ratio));
	}
	SetCs(S.Hand, HandCs);
	S.SolvedPalmCs = PalmCs;
}

void UBRArmsComponent::PoseFingers(FSide& S, const FTransform& HandCs, const FBRHandTarget& T, FName GunId, float Dt, bool bRight)
{
	float Target[5][5];
	GetPreset(T.Pose, GunId, Target);
	// round 3: fingers wrapped onto the gun surface for the home holds (index on the trigger / frame stays the preset)
	{
		const TMap<FName, FClosure>& Cm = bRight ? ClosureR : ClosureL;
		const FClosure* C = nullptr;
		if (!bRight && bHasAdsSupport && CurAds > 0.5f)
		{
			C = Cm.Find(FName(*(T.Pose.ToString() + TEXT("_ads"))));
		}
		if (!C)
		{
			C = Cm.Find(T.Pose);
		}
		if (C)
		{
			for (int32 F = 1; F < 5; ++F)
			{
				if (C->A[F][0] < 1e8f)
				{
					FMemory::Memcpy(Target[F], C->A[F], sizeof(float) * 5);
				}
			}
		}
	}
	if (bRight && T.Trigger > 0.0f)
	{
		for (int32 J = 0; J < 3; ++J)
		{
			Target[1][J] += GTriggerPull[J] * FMath::Clamp(T.Trigger, 0.0f, 1.0f);
		}
	}
	const float K = (Dt <= 0.0f || !S.bAngInit) ? 1.0f : 1.0f - FMath::Exp(-GFingerBlend * Dt);
	for (int32 F = 0; F < 5; ++F)
	{
		for (int32 I = 0; I < 5; ++I)
		{
			S.Ang[F][I] = FMath::Lerp(S.Ang[F][I], Target[F][I], K);
		}
	}
	S.bAngInit = true;
	const FTransform HandBindInv = S.Hand.Bind.Inverse();
	for (int32 F = 0; F < 5; ++F)
	{
		const float* A = S.Ang[F];
		FTransform ParentCs = HandCs;
		for (int32 J = 0; J < 3; ++J)
		{
			const FBone& B = S.Fingers[F][J];
			if (B.Index == INDEX_NONE)
			{
				break;
			}
			if (J == 0)
			{
				// parent (hand or an unposed metacarpal) carried rigidly by the hand
				const FTransform PBind = B.Local.Inverse() * B.Bind;   // Bind = Local * ParentBind
				ParentCs = PBind * HandBindInv * HandCs;
			}
			FQuat Q;
			if (F == 0)
			{
				if (J == 0)
				{
					Q = FQuat(S.ThumbInPlane, FMath::DegreesToRadians(A[0])) * FQuat(S.ThumbPalmar, FMath::DegreesToRadians(A[1])) *
					    FQuat(S.ThumbRoll, FMath::DegreesToRadians(A[2]));
				}
				else
				{
					Q = FQuat(B.FlexAxis, FMath::DegreesToRadians(A[J + 2]));
				}
			}
			else
			{
				Q = FQuat(B.FlexAxis, FMath::DegreesToRadians(A[J]));
				if (J == 0)
				{
					Q = FQuat(B.SpreadAxis, FMath::DegreesToRadians(A[3])) * Q;
				}
			}
			const FTransform Cs = FTransform(Q) * B.Local * ParentCs;
			SetCs(B, Cs);
			ParentCs = Cs;
		}
	}
}

void UBRArmsComponent::Solve(const FBRGunDef& Gun, const FBRHandTarget& Right, const FBRHandTarget& Left, float Ads, float Dt)
{
	if (!bReady)
	{
		return;
	}
	CurAds = Ads;
	const FBRFraming Fr = BRWeapon::GetFraming(Gun);   // round 4: shoulder offsets of the framing table
	const FTransform& Rel = GetRelativeTransform();
	auto ToCs = [&Rel](const FVector& CamPos) { return Rel.InverseTransformPosition(CamPos); };
	auto DirCs = [&Rel](const FVector& CamDir) { return Rel.InverseTransformVectorNoScale(CamDir); };
	auto PalmCs = [&Rel](const FTransform& Cam) { return Cam.GetRelativeTransform(Rel); };
	if (Right.bValid)
	{
		const FTransform P = PalmCs(Right.PalmCam);
		SolveArm(R, ToCs(BRWeapon::GodotCamToUE(Gun.ShoulderR + Fr.ShoulderROfs)), P, DirCs(BRWeapon::GunAxis(Gun.PoleR)));
		PoseFingers(R, R.PalmOff.Inverse() * P, Right, Gun.Id, Dt, true);
	}
	if (Left.bValid)
	{
		const FTransform P = PalmCs(Left.PalmCam);
		const FVector ShL = BRWeapon::GodotCamToUE(Gun.ShoulderL + Fr.ShoulderLOfs) + FVector(Gun.Reach * 100.0f * (1.0f - Ads), 0.0f, 0.0f);
		SolveArm(L, ToCs(ShL), P, DirCs(BRWeapon::GunAxis(Gun.PoleL)));
		PoseFingers(L, L.PalmOff.Inverse() * P, Left, Gun.Id, Dt, false);
	}
	// round 4: NaN guard + diagnostics (a NaN finger angle would persist forever through the exponential blend)
	{
		static int32 NanLogs = 0;
		for (FSide* Sd : {&R, &L})
		{
			bool bBad = !Sd->SolvedPalmCs.IsValid() || Sd->SolvedPalmCs.ContainsNaN();
			if (Sd == &R)
			{
				for (const FTransform& Bt : BoneSpaceTransforms)
				{
					if (Bt.ContainsNaN())
					{
						bBad = true;
						break;
					}
				}
			}
			for (int32 F = 0; F < 5 && !bBad; ++F)
			{
				for (int32 I = 0; I < 5; ++I)
				{
					bBad |= !FMath::IsFinite(Sd->Ang[F][I]);
				}
			}
			if (bBad)
			{
				if (NanLogs++ < 20)
				{
					UE_LOG(LogBRArms, Warning, TEXT("arms %s: non-finite solve (palm R %s | L %s | ads %.2f) -> reset"), Sd == &R ? TEXT("r") : TEXT("l"),
					       *Right.PalmCam.ToString(), *Left.PalmCam.ToString(), Ads);
				}
				FMemory::Memzero(Sd->Ang, sizeof(Sd->Ang));
				Sd->bAngInit = false;
				Sd->SolvedPalmCs = FTransform::Identity;
				if (const USkinnedAsset* Sa = GetSkinnedAsset())
				{
					const TArray<FTransform>& RefPose = Sa->GetRefSkeleton().GetRefBonePose();
					if (RefPose.Num() == BoneSpaceTransforms.Num())
					{
						BoneSpaceTransforms = RefPose;
					}
				}
			}
		}
	}
	RefreshBoneTransforms();   // push the pose now (the solve runs after the viewmodel, late in the owner's tick)
	if (ShadowTwin)
	{
		ShadowTwin->SetVisibility(IsVisible());
	}
}

// ─── round 3: finger closure onto the gun surface ───────────────────────────────────────────────────────────────────
namespace
{
const float GFingerR[5] = {1.08f, 0.98f, 1.01f, 0.96f, 0.88f};        // cm (fp_arms.gd FINGER_R)
const float GTipLen[5] = {3.5f, 2.563f, 3.138f, 3.011f, 2.331f};      // cm (rig_info.json tips_r)
const float GCurlMax[3] = {92.0f, 108.0f, 72.0f};
}

void UBRArmsComponent::FingerChain(const FSide& S, int32 F, const float* A, const FTransform& HandCs, FVector Pts[4], FVector Nrm[3]) const
{
	const FTransform HandBindInv = S.Hand.Bind.Inverse();
	FTransform ParentCs = HandCs;
	FTransform Cs = HandCs;
	for (int32 J = 0; J < 3; ++J)
	{
		const FBone& B = S.Fingers[F][J];
		if (B.Index == INDEX_NONE)
		{
			Pts[J + 1] = Pts[J];
			continue;
		}
		if (J == 0)
		{
			const FTransform PBind = B.Local.Inverse() * B.Bind;
			ParentCs = PBind * HandBindInv * HandCs;
		}
		FQuat Q = FQuat(B.FlexAxis, FMath::DegreesToRadians(A[J]));
		if (J == 0)
		{
			Q = FQuat(B.SpreadAxis, FMath::DegreesToRadians(A[3])) * Q;
		}
		Cs = FTransform(Q) * B.Local * ParentCs;
		Pts[J] = Cs.GetLocation();
		// palm side of the segment: the bind pose's "down" (T-pose palms down) carried by the posed bone
		Nrm[J] = Cs.GetRotation().RotateVector(B.Bind.GetRotation().UnrotateVector(-FVector::UpVector)).GetSafeNormal();
		ParentCs = Cs;
	}
	const FBone& B2 = S.Fingers[F][1];
	const FBone& B3 = S.Fingers[F][2];
	FVector Dir = FVector::ForwardVector;
	if (B2.Index != INDEX_NONE && B3.Index != INDEX_NONE)
	{
		const FVector Db = (B3.Bind.GetLocation() - B2.Bind.GetLocation()).GetSafeNormal();
		Dir = Cs.GetRotation().RotateVector(B3.Bind.GetRotation().UnrotateVector(Db)).GetSafeNormal();
	}
	Pts[3] = Pts[2] + Dir * GTipLen[F];
}

bool UBRArmsComponent::FingerHits(const FSide& S, int32 F, const float* A, const FTransform& HandCs, int32 FromSeg, const TArray<UPrimitiveComponent*>& Parts) const
{
	FVector Pc[4], Nc[3];
	FingerChain(S, F, A, HandCs, Pc, Nc);
	const FTransform W = GetComponentTransform();
	FVector P[4], N[3];
	for (int32 K = 0; K < 4; ++K)
	{
		P[K] = W.TransformPosition(Pc[K]);
	}
	for (int32 K = 0; K < 3; ++K)
	{
		N[K] = W.TransformVectorNoScale(Nc[K]);
	}
	const float Rad = GFingerR[F] * 0.9f;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRFingerProbe), true);
	FHitResult Hit;
	for (int32 K = FromSeg; K < 3; ++K)
	{
		const FVector A0 = P[K] + N[K] * Rad, A1 = P[K + 1] + N[K] * Rad;
		const FVector A1x = A1 + (A1 - A0).GetSafeNormal() * (K == 2 ? Rad * 0.6f : 0.0f);
		// W2 BODY: the other hand's closed fingers (capsules)
		for (int32 O = 0; O + 1 < ObstacleSegs.Num(); O += 2)
		{
			FVector C1, C2;
			FMath::SegmentDistToSegmentSafe(Pc[K], Pc[K + 1], ObstacleSegs[O], ObstacleSegs[O + 1], C1, C2);
			if (FVector::Dist(C1, C2) < GFingerR[F] * 0.85f + ObstacleRad[O / 2])
			{
				return true;
			}
		}
		for (UPrimitiveComponent* C : Parts)
		{
			if (C->LineTraceComponent(Hit, A0, A1x, Q) || C->LineTraceComponent(Hit, P[K], P[K + 1], Q))
			{
				return true;
			}
		}
	}
	return false;
}

void UBRArmsComponent::CloseHand(FSide& S, const FTransform& PalmCam, FName Pose, FName GunId, bool bSkipIndex, const TArray<UPrimitiveComponent*>& AllParts,
                                 FClosure& Out, int32& OutHits)
{
	OutHits = 0;
	const FTransform PalmCs = PalmCam.GetRelativeTransform(GetRelativeTransform());
	const FTransform HandCs = S.PalmOff.Inverse() * PalmCs;
	// only parts near the palm can stop a finger
	const FVector PalmW = GetComponentTransform().TransformPosition(PalmCs.GetLocation());
	TArray<UPrimitiveComponent*> Near;
	for (UPrimitiveComponent* C : AllParts)
	{
		if (C && FVector::Dist(C->Bounds.Origin, PalmW) < C->Bounds.SphereRadius + 13.0f)
		{
			Near.Add(C);
		}
	}
	float Pre[5][5];
	GetPreset(Pose, GunId, Pre);
	FMemory::Memcpy(Out.A, Pre, sizeof(Pre));
	for (int32 F = 1; F < 5; ++F)
	{
		Out.A[F][0] = 1e9f;   // "no closure": keep the preset
		if (bSkipIndex && F == 1)
		{
			continue;
		}
		float A[5] = {FMath::Min(Pre[F][0], 10.0f), FMath::Min(Pre[F][1], 15.0f), FMath::Min(Pre[F][2], 8.0f), Pre[F][3], Pre[F][4]};
		if (FingerHits(S, F, A, HandCs, 0, Near))
		{
			continue;   // already touching when nearly straight: the preset is as good as it gets
		}
		bool bAny = false;
		for (int32 Stage = 0; Stage < 3; ++Stage)
		{
			float Start[5], Goal[5], Cur[5];
			FMemory::Memcpy(Start, A, sizeof(A));
			FMemory::Memcpy(Goal, A, sizeof(A));
			for (int32 J = Stage; J < 3; ++J)
			{
				Goal[J] = FMath::Min(GCurlMax[J], Pre[F][J] + 25.0f);
			}
			auto Lerp = [&](float T)
			{
				for (int32 I = 0; I < 5; ++I)
				{
					Cur[I] = FMath::Lerp(Start[I], Goal[I], T);
				}
			};
			float Lo = 0.0f, Hi = 1.0f, Tt = 0.0f;
			bool bHit = false;
			while (Tt < 1.0f)
			{
				Tt = FMath::Min(1.0f, Tt + 0.1f);
				Lerp(Tt);
				if (FingerHits(S, F, Cur, HandCs, Stage, Near))
				{
					Hi = Tt;
					Lo = Tt - 0.1f;
					bHit = true;
					break;
				}
			}
			if (!bHit)
			{
				FMemory::Memcpy(A, Goal, sizeof(A));
				continue;
			}
			bAny = true;
			for (int32 It = 0; It < 4; ++It)
			{
				const float Mid = (Lo + Hi) * 0.5f;
				Lerp(Mid);
				if (FingerHits(S, F, Cur, HandCs, Stage, Near))
				{
					Hi = Mid;
				}
				else
				{
					Lo = Mid;
				}
			}
			Lerp(Lo);
			FMemory::Memcpy(A, Cur, sizeof(A));
		}
		if (bAny)
		{
			FMemory::Memcpy(Out.A[F], A, sizeof(A));
			++OutHits;
		}
	}
}

bool UBRArmsComponent::PalmGap(const FTransform& PalmCam, const TArray<UPrimitiveComponent*>& Parts, float& OutGapCm) const
{
	const FTransform PalmCs = PalmCam.GetRelativeTransform(GetRelativeTransform());
	const FTransform W = GetComponentTransform();
	const FVector P = W.TransformPosition(PalmCs.GetLocation());
	const FVector N = W.TransformVectorNoScale(PalmCs.GetRotation().GetAxisZ()).GetSafeNormal();   // back of the hand
	const FVector Side = W.TransformVectorNoScale(PalmCs.GetRotation().GetAxisY()).GetSafeNormal();
	const FVector Fw = W.TransformVectorNoScale(PalmCs.GetRotation().GetAxisX()).GetSafeNormal();
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRPalmProbe), true);
	// several probes over the palm (centre, toward the fingers, heel, both sides): the CLOSEST surface along the normal
	// decides (a palm wrapped round a grip touches it on its centre line)
	const FVector Ofs[5] = {FVector::ZeroVector, Fw * 1.8f, -Fw * 1.8f, Side * 1.5f, -Side * 1.5f};
	bool bAny = false;
	float Best = 1e9f;
	for (const FVector& O : Ofs)
	{
		const FVector A = P + O + N * 4.0f, B = P + O - N * 3.5f;
		for (UPrimitiveComponent* C : Parts)
		{
			FHitResult Hit;
			if (C && C->LineTraceComponent(Hit, A, B, Q))
			{
				const float G = static_cast<float>(FVector::DotProduct(P + O - Hit.ImpactPoint, N));
				if (G < Best)
				{
					Best = G;
				}
				bAny = true;
			}
		}
	}
	OutGapCm = Best;
	return bAny;
}

bool UBRArmsComponent::SolveTriggerFinger(const FTransform& PalmCam, const FBRGunDef& Gun, const UBRViewmodelComponent* Vm, const TArray<UPrimitiveComponent*>& Parts,
                                          float Out[5], float& OutErrCm)
{
	// trigger blade: the part whose mesh name contains "trigger"; its front face at ~40 % of the blade height
	UStaticMeshComponent* Trig = nullptr;
	for (UPrimitiveComponent* C : Parts)
	{
		UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C);
		if (Sm && Sm->GetStaticMesh() && Sm->GetStaticMesh()->GetName().Contains(TEXT("trigger")))
		{
			Trig = Sm;
			break;
		}
	}
	if (!Trig)
	{
		return false;
	}
	// gun-root frame: X toward the muzzle, Z up
	const FTransform Root = Vm->GetGunRootInCamera() * GetAttachParent()->GetComponentTransform();
	const FBox Lb = Trig->GetStaticMesh()->GetBoundingBox();
	FBox Rb(ForceInit);
	for (int32 K = 0; K < 8; ++K)
	{
		const FVector Corner((K & 1) ? Lb.Max.X : Lb.Min.X, (K & 2) ? Lb.Max.Y : Lb.Min.Y, (K & 4) ? Lb.Max.Z : Lb.Min.Z);
		Rb += Root.InverseTransformPosition(Trig->GetComponentTransform().TransformPosition(Corner));
	}
	// the exposed blade hangs below the receiver: use the lower 60 % of the part, probe its front face at 40 % height
	const float Z = Rb.Min.Z + (Rb.Max.Z - Rb.Min.Z) * 0.25f;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRTriggerProbe), true);
	FHitResult Hit;
	const FVector A = Root.TransformPosition(FVector(Rb.Max.X + 3.0, Rb.GetCenter().Y, Z));
	const FVector B = Root.TransformPosition(FVector(Rb.Min.X - 0.5, Rb.GetCenter().Y, Z));
	if (!Trig->LineTraceComponent(Hit, A, B, Q))
	{
		return false;
	}
	const FVector TrigW = Hit.ImpactPoint + Root.TransformVectorNoScale(FVector(0.15, 0.0, 0.0));
	const FTransform PalmCs = PalmCam.GetRelativeTransform(GetRelativeTransform());
	const FTransform HandCs = R.PalmOff.Inverse() * PalmCs;
	const FVector TrigCs = GetComponentTransform().InverseTransformPosition(TrigW);
	float Best = 1e9f;
	float A5[5] = {0, 0, 0, 0, 0}, Bst[5] = {0, 0, 0, 0, 0};
	auto Eval = [&](const float* Ang) -> float
	{
		FVector Pts[4], Nrm[3];
		FingerChain(R, 1, Ang, HandCs, Pts, Nrm);
		// pad of the distal phalanx (first crease): 40 % along the segment, on the palm side
		const FVector Pad = FMath::Lerp(Pts[2], Pts[3], 0.45f) + Nrm[2] * GFingerR[1] * 0.85f;
		return static_cast<float>(FVector::Dist(Pad, TrigCs));
	};
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const float Step = Pass == 0 ? 5.0f : 1.0f;
		const float C0 = Pass == 0 ? 0.0f : Bst[0] - 5.0f, C1 = Pass == 0 ? 0.0f : Bst[1] - 5.0f, C3 = Pass == 0 ? 0.0f : Bst[3] - 5.0f;
		const int32 N0 = Pass == 0 ? 17 : 11, N1 = Pass == 0 ? 21 : 11, N3 = Pass == 0 ? 13 : 11;
		for (int32 I = 0; I < N0; ++I)
		{
			for (int32 J = 0; J < N1; ++J)
			{
				for (int32 K = 0; K < N3; ++K)
				{
					A5[0] = Pass == 0 ? -10.0f + I * Step : C0 + I * Step;
					A5[1] = Pass == 0 ? J * Step : C1 + J * Step;
					A5[2] = FMath::Clamp(A5[1] * 0.55f, 0.0f, 60.0f);
					A5[3] = Pass == 0 ? -35.0f + K * Step : C3 + K * Step;
					if (A5[1] < 0.0f || A5[0] < -15.0f)
					{
						continue;
					}
					const float E = Eval(A5);
					if (E < Best)
					{
						Best = E;
						FMemory::Memcpy(Bst, A5, sizeof(A5));
					}
				}
			}
		}
	}
	FMemory::Memcpy(Out, Bst, sizeof(Bst));
	OutErrCm = Best;
	return true;
}

void UBRArmsComponent::ComputeClosure(const FBRGunDef& Gun, UBRViewmodelComponent* Vm)
{
	ClearClosure();
	bHasAdsSupport = false;
	if (!bReady || !Vm)
	{
		return;
	}
	TArray<UPrimitiveComponent*> Parts;
	Vm->GetPartComponents(Parts);
	// complex-trace the gun parts only for the search (they never collide with anything otherwise)
	for (UPrimitiveComponent* C : Parts)
	{
		C->SetCollisionResponseToAllChannels(ECR_Ignore);
		C->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	}
	const double T0 = FPlatformTime::Seconds();
	int32 Hits = 0, H = 0;
	FTransform Palm;
	FClosure C;
	// W2 BODY: palm contact. Each home hold slides along its palm normal until the palm surface rests on the gun (anchors
	// tuned on other meshes left palms floating 1-2 cm off the grip or sunk into the fore-end)
	Vm->ClearHomeCorrections();
	if (CVarPalmContact.GetValueOnGameThread() != 0 && !BRWeapon::LegacyGrip())
	{
		for (int32 Which = 0; Which < 3; ++Which)
		{
			float Gap = 0.0f;
			if (Vm->GetHomePalmCam(Which, Palm) && PalmGap(Palm, Parts, Gap) && FMath::Abs(Gap) < 3.0f)
			{
				const float Move = -(Gap - 0.12f);   // leave ~1 mm (glove padding)
				Vm->SetHomeCorrection(Which, Palm.GetRotation().GetAxisZ() * FMath::Clamp(Move, -2.5f, 2.5f));
				UE_LOG(LogBRArms, Log, TEXT("palm contact %s hold %d: gap %.2f cm -> moved %.2f cm along the palm normal"), *Gun.Id.ToString(), Which, Gap, Move);
			}
		}
	}
	if (Vm->GetHomePalmCam(0, Palm))
	{
		for (const FName& P : {Gun.GripPose, Gun.TriggerPose})
		{
			CloseHand(R, Palm, P, Gun.Id, true, Parts, C, H);
			if (H > 0)
			{
				ClosureR.Add(P, C);
				Hits += H;
			}
		}
		// W2 BODY: trigger finger pad on the trigger blade
		float Ix[5], Err = 0.0f;
		if (CVarTriggerIk.GetValueOnGameThread() != 0 && !BRWeapon::LegacyGrip() && SolveTriggerFinger(Palm, Gun, Vm, Parts, Ix, Err))
		{
			FClosure& Tc = ClosureR.FindOrAdd(Gun.TriggerPose);
			if (Tc.A[0][0] == 0.0f && Tc.A[1][0] == 0.0f && Tc.A[2][0] == 0.0f)   // fresh entry: start from the preset
			{
				GetPreset(Gun.TriggerPose, Gun.Id, Tc.A);
				for (int32 F = 1; F < 5; ++F)
				{
					Tc.A[F][0] = 1e9f;
				}
			}
			if (Err < 2.5f)
			{
				FMemory::Memcpy(Tc.A[1], Ix, sizeof(Ix));
			}
			UE_LOG(LogBRArms, Log, TEXT("trigger finger %s: mcp %.0f pip %.0f dip %.0f spread %.0f, pad %.2f cm from the blade%s"), *Gun.Id.ToString(), Ix[0], Ix[1], Ix[2], Ix[3], Err,
			       Err < 2.5f ? TEXT("") : TEXT(" (too far: grip anchor?)"));
		}
	}
	// W2 BODY: the support fingers must wrap OVER the firing hand (two-hand pistol grip), never through it
	ObstacleSegs.Reset();
	ObstacleRad.Reset();
	if (Vm->GetHomePalmCam(0, Palm))
	{
		const FTransform HandR = R.PalmOff.Inverse() * Palm.GetRelativeTransform(GetRelativeTransform());
		float Ang[5][5];
		GetPreset(Gun.GripPose, Gun.Id, Ang);
		if (const FClosure* Cg = ClosureR.Find(Gun.GripPose))
		{
			for (int32 F = 1; F < 5; ++F)
			{
				if (Cg->A[F][0] < 1e8f)
				{
					FMemory::Memcpy(Ang[F], Cg->A[F], sizeof(float) * 5);
				}
			}
		}
		for (int32 F = 2; F < 5; ++F)   // middle, ring, pinky (the index is on the frame / trigger)
		{
			FVector Pts[4], Nrm[3];
			FingerChain(R, F, Ang[F], HandR, Pts, Nrm);
			for (int32 K = 0; K < 3; ++K)
			{
				ObstacleSegs.Add(Pts[K]);
				ObstacleSegs.Add(Pts[K + 1]);
				ObstacleRad.Add(GFingerR[F]);
			}
		}
	}
	if (Vm->GetHomePalmCam(1, Palm))
	{
		for (const FName& P : {Gun.SupportPose, Gun.SupportPoseAds})
		{
			CloseHand(L, Palm, P, Gun.Id, false, Parts, C, H);
			if (H > 0)
			{
				ClosureL.Add(P, C);
				Hits += H;
			}
		}
	}
	if (Vm->GetHomePalmCam(2, Palm))
	{
		CloseHand(L, Palm, Gun.SupportPoseAds, Gun.Id, false, Parts, C, H);
		if (H > 0)
		{
			ClosureL.Add(FName(*(Gun.SupportPoseAds.ToString() + TEXT("_ads"))), C);
			Hits += H;
			bHasAdsSupport = true;
		}
	}
	ObstacleSegs.Reset();
	ObstacleRad.Reset();
	for (UPrimitiveComponent* Pc : Parts)
	{
		Pc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	UE_LOG(LogBRArms, Log, TEXT("finger closure %s: %d fingers wrapped (%d right / %d left poses) in %.1f ms over %d parts"), *Gun.Id.ToString(), Hits,
	       ClosureR.Num(), ClosureL.Num(), (FPlatformTime::Seconds() - T0) * 1000.0, Parts.Num());
}
