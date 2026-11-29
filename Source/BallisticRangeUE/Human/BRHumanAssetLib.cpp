// HUMANASSET (wave 4): see BRHumanAssetLib.h.
#include "Human/BRHumanAssetLib.h"
#include "Animation/AnimSequence.h"
#include "Animation/SkeletalMeshActor.h"
#include "Animation/Skeleton.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Engine/Engine.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpression.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Data/BRGameData.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRHumanAsset, Log, All);

namespace BRHumanAsset
{
static FVector Vec(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector& Def = FVector::ZeroVector)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (!O.IsValid() || !O->TryGetArrayField(Key, A) || A->Num() < 3)
	{
		return Def;
	}
	return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
}

static double Num(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, double Def = 0.0)
{
	double V = Def;
	if (O.IsValid())
	{
		O->TryGetNumberField(Key, V);
	}
	return V;
}
} // namespace BRHumanAsset

FString UBRHumanAssetLib::ConfigureSkeleton(USkeleton* Skeleton, USkeleton* CompatibleSource, USkeletalMesh* RefPoseMesh)
{
#if WITH_EDITOR
	if (!Skeleton)
	{
		return TEXT("ERROR no skeleton");
	}
	Skeleton->Modify();
	if (RefPoseMesh)
	{
		// the skeleton's own reference pose (used by compatible-skeleton remapping and previews) = this mesh's ref pose
		Skeleton->UpdateReferencePoseFromMesh(RefPoseMesh);
	}
	const FReferenceSkeleton& Ref = Skeleton->GetReferenceSkeleton();
	int32 NSkel = 0, NAnim = 0, NScaled = 0;
	for (int32 I = 0; I < Ref.GetRawBoneNum(); ++I)
	{
		const FString N = Ref.GetBoneName(I).ToString();
		EBoneTranslationRetargetingMode::Type M = EBoneTranslationRetargetingMode::Skeleton;
		if (N == TEXT("root") || N.StartsWith(TEXT("ik_")) || N == TEXT("interaction") || N == TEXT("center_of_mass"))
		{
			M = EBoneTranslationRetargetingMode::Animation;
			++NAnim;
		}
		else if (N == TEXT("pelvis"))
		{
			M = EBoneTranslationRetargetingMode::AnimationScaled;
			++NScaled;
		}
		else
		{
			++NSkel;
		}
		Skeleton->SetBoneTranslationRetargetingMode(I, M, false);
	}
	if (CompatibleSource)
	{
		Skeleton->AddCompatibleSkeleton(CompatibleSource);
	}
	Skeleton->MarkPackageDirty();
	const FTransform RootRef = Skeleton->GetReferenceSkeleton().GetRefBonePose().Num() ? Skeleton->GetReferenceSkeleton().GetRefBonePose()[0] : FTransform::Identity;
	return FString::Printf(TEXT("skeleton %s: %d bones Skeleton, %d Animation, %d AnimationScaled; compatible %s; root ref scale %s"), *Skeleton->GetName(), NSkel, NAnim,
	                       NScaled, CompatibleSource ? *CompatibleSource->GetName() : TEXT("-"), *RootRef.GetScale3D().ToString());
#else
	return TEXT("ERROR editor only");
#endif
}

FString UBRHumanAssetLib::BuildPhysicsAsset(UPhysicsAsset* PA, USkeletalMesh* Mesh, const FString& SpecJson)
{
#if WITH_EDITOR
	using namespace BRHumanAsset;
	if (!PA || !Mesh)
	{
		return TEXT("ERROR null asset");
	}
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(SpecJson);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return TEXT("ERROR bad json");
	}
	PA->Modify();
	PA->SkeletalBodySetups.Empty();
	PA->ConstraintSetup.Empty();
	PA->CollisionDisableTable.Empty();
	double TotalKg = 0.0;
	int32 NShapes = 0;
	const TArray<TSharedPtr<FJsonValue>>* Bodies = nullptr;
	if (Root->TryGetArrayField(TEXT("bodies"), Bodies))
	{
		for (const TSharedPtr<FJsonValue>& BV : *Bodies)
		{
			const TSharedPtr<FJsonObject> B = BV->AsObject();
			USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(PA, NAME_None, RF_Transactional);
			BS->BoneName = FName(*B->GetStringField(TEXT("bone")));
			BS->PhysicsType = PhysType_Default;
			BS->CollisionTraceFlag = CTF_UseSimpleAsComplex;
			BS->bConsiderForBounds = true;
			const double Kg = Num(B, TEXT("massKg"), 1.0);
			BS->DefaultInstance.SetMassOverride(static_cast<float>(Kg), true);
			BS->DefaultInstance.SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics, false);
			BS->DefaultInstance.LinearDamping = static_cast<float>(Num(B, TEXT("linearDamping"), 0.05));
			BS->DefaultInstance.AngularDamping = static_cast<float>(Num(B, TEXT("angularDamping"), 0.6));
			TotalKg += Kg;
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (B->TryGetArrayField(TEXT("sphyls"), Arr))
			{
				for (const TSharedPtr<FJsonValue>& SV : *Arr)
				{
					const TSharedPtr<FJsonObject> S = SV->AsObject();
					FKSphylElem E(static_cast<float>(Num(S, TEXT("radius"), 5.0)), static_cast<float>(Num(S, TEXT("length"), 10.0)));
					E.Center = Vec(S, TEXT("center"));
					const FVector Axis = Vec(S, TEXT("axis"), FVector::ZAxisVector).GetSafeNormal();
					E.Rotation = FQuat::FindBetweenNormals(FVector::ZAxisVector, Axis).Rotator();
					BS->AggGeom.SphylElems.Add(E);
					++NShapes;
				}
			}
			if (B->TryGetArrayField(TEXT("convex"), Arr))
			{
				for (const TSharedPtr<FJsonValue>& CV : *Arr)
				{
					FKConvexElem C;
					for (const TSharedPtr<FJsonValue>& PV : CV->AsArray())
					{
						const TArray<TSharedPtr<FJsonValue>>& P3 = PV->AsArray();
						C.VertexData.Add(FVector(P3[0]->AsNumber(), P3[1]->AsNumber(), P3[2]->AsNumber()));
					}
					C.UpdateElemBox();
					BS->AggGeom.ConvexElems.Add(C);
					++NShapes;
				}
			}
			if (B->TryGetArrayField(TEXT("spheres"), Arr))
			{
				for (const TSharedPtr<FJsonValue>& SV : *Arr)
				{
					const TSharedPtr<FJsonObject> S = SV->AsObject();
					FKSphereElem E(static_cast<float>(Num(S, TEXT("radius"), 5.0)));
					E.Center = Vec(S, TEXT("center"));
					BS->AggGeom.SphereElems.Add(E);
					++NShapes;
				}
			}
			BS->InvalidatePhysicsData();
			BS->CreatePhysicsMeshes();
			PA->SkeletalBodySetups.Add(BS);
		}
	}
	PA->UpdateBodySetupIndexMap();
	PA->UpdateBoundsBodiesArray();
	int32 NCons = 0;
	const TArray<TSharedPtr<FJsonValue>>* Cons = nullptr;
	if (Root->TryGetArrayField(TEXT("constraints"), Cons))
	{
		for (const TSharedPtr<FJsonValue>& CV : *Cons)
		{
			const TSharedPtr<FJsonObject> C = CV->AsObject();
			UPhysicsConstraintTemplate* CT = NewObject<UPhysicsConstraintTemplate>(PA, NAME_None, RF_Transactional);
			FConstraintInstance& CI = CT->DefaultInstance;
			const FName Child(*C->GetStringField(TEXT("child")));
			const FName Parent(*C->GetStringField(TEXT("parent")));
			CI.JointName = Child;
			CI.ConstraintBone1 = Child;   // body 1 = child
			CI.ConstraintBone2 = Parent;  // body 2 = parent
			CI.Pos1 = Vec(C, TEXT("pos1"));
			CI.PriAxis1 = Vec(C, TEXT("pri1"), FVector::XAxisVector).GetSafeNormal();
			CI.SecAxis1 = Vec(C, TEXT("sec1"), FVector::YAxisVector).GetSafeNormal();
			CI.Pos2 = Vec(C, TEXT("pos2"));
			CI.PriAxis2 = Vec(C, TEXT("pri2"), FVector::XAxisVector).GetSafeNormal();
			CI.SecAxis2 = Vec(C, TEXT("sec2"), FVector::YAxisVector).GetSafeNormal();
			CI.SetLinearLimits(LCM_Locked, LCM_Locked, LCM_Locked, 0.f);
			CI.SetAngularSwing1Limit(ACM_Limited, static_cast<float>(Num(C, TEXT("swing1"), 30.0)));
			CI.SetAngularSwing2Limit(ACM_Limited, static_cast<float>(Num(C, TEXT("swing2"), 30.0)));
			CI.SetAngularTwistLimit(ACM_Limited, static_cast<float>(Num(C, TEXT("twist"), 20.0)));
			CI.SetDisableCollision(true);
			// anatomical end stops are hard (the default soft cone let knees reach 160 deg against a 140 deg limit)
			CI.ProfileInstance.ConeLimit.bSoftConstraint = Num(C, TEXT("softLimits"), 0.0) > 0.5;
			CI.ProfileInstance.TwistLimit.bSoftConstraint = Num(C, TEXT("softLimits"), 0.0) > 0.5;
			CT->SetDefaultProfile(CI);
			PA->ConstraintSetup.Add(CT);
			++NCons;
		}
	}
	int32 NNoCol = 0;
	const TArray<TSharedPtr<FJsonValue>>* NoCol = nullptr;
	if (Root->TryGetArrayField(TEXT("noCollide"), NoCol))
	{
		for (const TSharedPtr<FJsonValue>& PV : *NoCol)
		{
			const TArray<TSharedPtr<FJsonValue>>& P2 = PV->AsArray();
			const int32 A = PA->FindBodyIndex(FName(*P2[0]->AsString()));
			const int32 B = PA->FindBodyIndex(FName(*P2[1]->AsString()));
			if (A != INDEX_NONE && B != INDEX_NONE)
			{
				PA->DisableCollision(A, B);
				++NNoCol;
			}
		}
	}
	PA->SetPreviewMesh(Mesh, true);
	Mesh->Modify();
	Mesh->SetPhysicsAsset(PA);
	PA->RefreshPhysicsAssetChange();
	PA->MarkPackageDirty();
	Mesh->MarkPackageDirty();
	return FString::Printf(TEXT("physics %s: %d bodies (%d shapes) %.1f kg, %d constraints, %d no-collide pairs"), *PA->GetName(),
	                       PA->SkeletalBodySetups.Num(), NShapes, TotalKg, NCons, NNoCol);
#else
	return TEXT("ERROR editor only");
#endif
}

FString UBRHumanAssetLib::ConnectPixelDepthOffset(UMaterial* Material, UMaterialExpression* Expr, const FString& OutputName)
{
#if WITH_EDITORONLY_DATA
	if (!Material || !Expr || !Material->GetEditorOnlyData())
	{
		return TEXT("ERROR null");
	}
	int32 Index = INDEX_NONE;
	const TArray<FExpressionOutput>& Outs = Expr->GetOutputs();
	for (int32 I = 0; I < Outs.Num(); ++I)
	{
		if (Outs[I].OutputName.ToString() == OutputName)
		{
			Index = I;
			break;
		}
	}
	if (Index == INDEX_NONE)
	{
		return FString::Printf(TEXT("ERROR no output %s on %s"), *OutputName, *Expr->GetName());
	}
	Material->Modify();
	Material->GetEditorOnlyData()->PixelDepthOffset.Connect(Index, Expr);
	return FString::Printf(TEXT("PixelDepthOffset <- %s[%d] %s"), *Expr->GetName(), Index, *OutputName);
#else
	return TEXT("ERROR editor only");
#endif
}

FString UBRHumanAssetLib::DumpPhysicsAsset(UPhysicsAsset* PA)
{
	if (!PA)
	{
		return TEXT("{}");
	}
	FString S = TEXT("{\"bodies\":[");
	for (int32 I = 0; I < PA->SkeletalBodySetups.Num(); ++I)
	{
		const USkeletalBodySetup* B = PA->SkeletalBodySetups[I];
		if (!B)
		{
			continue;
		}
		const FKAggregateGeom& G = B->AggGeom;
		S += FString::Printf(TEXT("%s{\"bone\":\"%s\",\"mass\":%.3f,\"massOverride\":%d,\"sphyl\":["), I ? TEXT(",") : TEXT(""), *B->BoneName.ToString(),
		                     B->DefaultInstance.GetMassOverride(), B->DefaultInstance.bOverrideMass ? 1 : 0);
		for (int32 K = 0; K < G.SphylElems.Num(); ++K)
		{
			const FKSphylElem& E = G.SphylElems[K];
			S += FString::Printf(TEXT("%s{\"c\":[%.2f,%.2f,%.2f],\"rot\":[%.1f,%.1f,%.1f],\"r\":%.2f,\"len\":%.2f}"), K ? TEXT(",") : TEXT(""), E.Center.X,
			                     E.Center.Y, E.Center.Z, E.Rotation.Pitch, E.Rotation.Yaw, E.Rotation.Roll, E.Radius, E.Length);
		}
		S += FString::Printf(TEXT("],\"boxes\":%d,\"spheres\":%d,\"convex\":%d,\"tapered\":%d}"), G.BoxElems.Num(), G.SphereElems.Num(),
		                     G.ConvexElems.Num(), G.TaperedCapsuleElems.Num());
	}
	S += TEXT("],\"constraints\":[");
	for (int32 I = 0; I < PA->ConstraintSetup.Num(); ++I)
	{
		const UPhysicsConstraintTemplate* T = PA->ConstraintSetup[I];
		if (!T)
		{
			continue;
		}
		const FConstraintInstance& C = T->DefaultInstance;
		S += FString::Printf(TEXT("%s{\"child\":\"%s\",\"parent\":\"%s\",\"swing1\":[%d,%.1f],\"swing2\":[%d,%.1f],\"twist\":[%d,%.1f],")
		                     TEXT("\"pri1\":[%.3f,%.3f,%.3f],\"sec1\":[%.3f,%.3f,%.3f],\"pri2\":[%.3f,%.3f,%.3f],\"sec2\":[%.3f,%.3f,%.3f],\"angOffset\":[%.1f,%.1f,%.1f]}"),
		                     I ? TEXT(",") : TEXT(""), *C.ConstraintBone1.ToString(), *C.ConstraintBone2.ToString(), (int32)C.GetAngularSwing1Motion(),
		                     C.GetAngularSwing1Limit(), (int32)C.GetAngularSwing2Motion(), C.GetAngularSwing2Limit(), (int32)C.GetAngularTwistMotion(),
		                     C.GetAngularTwistLimit(), C.PriAxis1.X, C.PriAxis1.Y, C.PriAxis1.Z, C.SecAxis1.X, C.SecAxis1.Y, C.SecAxis1.Z, C.PriAxis2.X,
		                     C.PriAxis2.Y, C.PriAxis2.Z, C.SecAxis2.X, C.SecAxis2.Y, C.SecAxis2.Z, C.AngularRotationOffset.Pitch, C.AngularRotationOffset.Yaw,
		                     C.AngularRotationOffset.Roll);
	}
	S += TEXT("]}");
	return S;
}

FBRHitResponse UBRHumanHitLog::OnBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	UE_LOG(LogBRHumanAsset, Display, TEXT("BRH HIT actor=%s comp=%s bone=%s item=%d at=%s E=%.0f J v=%.0f m/s dist=%.1f m"),
	       Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("-"), Hit.GetComponent() ? *Hit.GetComponent()->GetName() : TEXT("-"),
	       *Hit.BoneName.ToString(), Hit.Item, *Hit.ImpactPoint.ToString(), Bullet.EnergyJ, Bullet.SpeedMs, DistM);
	FBRHitResponse R;
	R.bHandled = true;  // test harness only: no generic destruction / FX on the test bodies
	return R;
}
BR_REGISTER_BEHAVIOUR("brh_hitlog", UBRHumanHitLog)

// ------------------------------------------------------------------------------------------------ test console
namespace BRHumanAsset
{
static TArray<TWeakObjectPtr<ASkeletalMeshActor>> GHumans;
static TWeakObjectPtr<ACameraActor> GCam;
static const TCHAR* GIds[] = {TEXT("m01"), TEXT("f01"), TEXT("m02"), TEXT("f02"), TEXT("m03"), TEXT("f03"), TEXT("m04")};

static FString Opt(const TArray<FString>& A, const TCHAR* Key, const FString& Def)
{
	const FString P = FString(Key) + TEXT("=");
	for (const FString& S : A)
	{
		if (S.StartsWith(P))
		{
			return S.Mid(P.Len());
		}
	}
	return Def;
}

static ASkeletalMeshActor* Spawn(UWorld* W, const FString& Id, FVector Loc, float FacingYaw, const FString& Anim)
{
	// Config/BRData/Human/variants.json (HUMANASSET): body = leader (torso, physics asset), sections = Leader Pose followers
	const TSharedPtr<FJsonObject> All = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("variants.json"));
	const TSharedPtr<FJsonObject> V = BRData::Obj(All, FString::Printf(TEXT("variants.%s"), *Id));
	const FString Path = V.IsValid() ? BRData::Str(V, TEXT("body")) : FString::Printf(TEXT("/Game/BRHuman/%s/SKM_BRH_%s.SKM_BRH_%s"), *Id, *Id, *Id);
	USkeletalMesh* M = LoadObject<USkeletalMesh>(nullptr, *Path);
	if (!M)
	{
		UE_LOG(LogBRHumanAsset, Warning, TEXT("BRH spawn: no mesh %s"), *Path);
		return nullptr;
	}
	// stand on the ground
	FHitResult G;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRHumanGround), false);
	for (const TWeakObjectPtr<ASkeletalMeshActor>& H : GHumans)
	{
		if (H.IsValid())
		{
			Q.AddIgnoredActor(H.Get());
		}
	}
	if (W->LineTraceSingleByChannel(G, Loc + FVector(0, 0, 3000), Loc - FVector(0, 0, 10000), ECC_Visibility, Q))
	{
		Loc.Z = G.ImpactPoint.Z;
	}
	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	// the mesh faces +Y (UE5 mannequin convention): actor yaw = facing - 90
	ASkeletalMeshActor* A = W->SpawnActor<ASkeletalMeshActor>(Loc, FRotator(0, FacingYaw - 90.f, 0), P);
	if (!A)
	{
		return nullptr;
	}
	USkeletalMeshComponent* C = A->GetSkeletalMeshComponent();
	C->SetMobility(EComponentMobility::Movable);
	C->SetSkeletalMeshAsset(M);
	C->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	C->SetCollisionObjectType(ECC_PhysicsBody);
	C->SetCollisionResponseToAllChannels(ECR_Block);
	C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
	C->SetGenerateOverlapEvents(false);
	C->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	if (V.IsValid())
	{
		if (UPhysicsAsset* Pa = LoadObject<UPhysicsAsset>(nullptr, *BRData::Str(V, TEXT("physicsAsset"))))
		{
			C->SetPhysicsAsset(Pa, true);
		}
		const TArray<TSharedPtr<FJsonValue>>* Secs = nullptr;
		if (V->TryGetArrayField(TEXT("sections"), Secs))
		{
			for (const TSharedPtr<FJsonValue>& SV : *Secs)
			{
				const TSharedPtr<FJsonObject> SO = SV->AsObject();
				USkeletalMesh* SM = SO.IsValid() ? LoadObject<USkeletalMesh>(nullptr, *BRData::Str(SO, TEXT("mesh"))) : nullptr;
				if (!SM)
				{
					continue;
				}
				USkeletalMeshComponent* F = NewObject<USkeletalMeshComponent>(A, FName(*BRData::Str(SO, TEXT("name"), SM->GetName())));
				F->SetSkeletalMeshAsset(SM);
				F->SetupAttachment(C);
				F->SetLeaderPoseComponent(C);
				F->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				F->bCastDynamicShadow = true;
				A->AddInstanceComponent(F);
				F->RegisterComponent();
			}
		}
	}
	if (Anim != TEXT("none"))
	{
		const FString AP = Anim == TEXT("idle") ? TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle") : Anim;
		if (UAnimSequence* S = LoadObject<UAnimSequence>(nullptr, *AP))
		{
			C->SetAnimationMode(EAnimationMode::AnimationSingleNode);
			C->PlayAnimation(S, true);
			UE_LOG(LogBRHumanAsset, Display, TEXT("BRH anim %s on %s (anim skeleton %s, mesh skeleton %s) playing=%d"), *S->GetName(), *Id,
			       S->GetSkeleton() ? *S->GetSkeleton()->GetName() : TEXT("-"), M->GetSkeleton() ? *M->GetSkeleton()->GetName() : TEXT("-"),
			       C->IsPlaying() ? 1 : 0);
		}
		else
		{
			UE_LOG(LogBRHumanAsset, Warning, TEXT("BRH spawn: no anim %s"), *AP);
		}
	}
	A->Tags.Add(TEXT("BRHuman"));
	A->Tags.Add(TEXT("BRNoDestruct"));
	A->Tags.Add(FName(*(TEXT("BRHumanId=") + Id)));
	if (UBRHumanHitLog* B = NewObject<UBRHumanHitLog>(A, TEXT("BRHumanHitLog")))
	{
		B->Type = TEXT("brh_hitlog");
		A->AddInstanceComponent(B);
		B->RegisterComponent();
	}
	GHumans.Add(A);
	UE_LOG(LogBRHumanAsset, Display, TEXT("BRH spawned %d %s at %s facing %.0f: physics %s, mass %.1f kg"), GHumans.Num() - 1, *Id, *Loc.ToString(), FacingYaw,
	       M->GetPhysicsAsset() ? *M->GetPhysicsAsset()->GetName() : TEXT("NONE"), C->GetMass());
	return A;
}

static void CmdSpawn(const TArray<FString>& A, UWorld* W)
{
	if (!W || A.Num() < 1)
	{
		UE_LOG(LogBRHumanAsset, Warning, TEXT("usage: br.human.Spawn <id|all> [x y z] [facingYaw] [anim=idle|none|path] [gap=cm]"));
		return;
	}
	FVector L(800, 0, 0);
	float Yaw = 180.f;
	if (A.Num() >= 4 && A[1].IsNumeric())
	{
		L = FVector(FCString::Atof(*A[1]), FCString::Atof(*A[2]), FCString::Atof(*A[3]));
	}
	if (A.Num() >= 5 && A[4].IsNumeric())
	{
		Yaw = FCString::Atof(*A[4]);
	}
	const FString Anim = Opt(A, TEXT("anim"), TEXT("idle"));
	if (A[0] == TEXT("all"))
	{
		const float Gap = FCString::Atof(*Opt(A, TEXT("gap"), TEXT("110")));
		const int32 N = UE_ARRAY_COUNT(GIds);
		for (int32 I = 0; I < N; ++I)
		{
			Spawn(W, GIds[I], L + FVector(0, (I - (N - 1) * 0.5f) * Gap, 0), Yaw, Anim);
		}
	}
	else
	{
		Spawn(W, A[0], L, Yaw, Anim);
	}
}

static void CmdRagdoll(const TArray<FString>& A, UWorld* W)
{
	const bool bOn = A.Num() < 2 || A[1] != TEXT("0");
	FVector Imp = FVector::ZeroVector;
	const FString IS = Opt(A, TEXT("impulse"), TEXT(""));
	if (!IS.IsEmpty())
	{
		TArray<FString> P;
		IS.ParseIntoArray(P, TEXT(","));
		if (P.Num() == 3)
		{
			Imp = FVector(FCString::Atof(*P[0]), FCString::Atof(*P[1]), FCString::Atof(*P[2]));
		}
	}
	for (int32 I = 0; I < GHumans.Num(); ++I)
	{
		if (!GHumans[I].IsValid() || (A.Num() > 0 && A[0] != TEXT("all") && FCString::Atoi(*A[0]) != I))
		{
			continue;
		}
		USkeletalMeshComponent* C = GHumans[I]->GetSkeletalMeshComponent();
		if (bOn)
		{
			C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore);
			C->SetAllBodiesSimulatePhysics(true);
			C->SetSimulatePhysics(true);
			C->WakeAllRigidBodies();
			if (!Imp.IsNearlyZero())
			{
				C->AddImpulse(Imp, TEXT("spine_04"), true);
			}
		}
		else
		{
			C->SetSimulatePhysics(false);
			C->SetAllBodiesSimulatePhysics(false);
		}
		UE_LOG(LogBRHumanAsset, Display, TEXT("BRH ragdoll %d %s (%d bodies, %.1f kg)"), I, bOn ? TEXT("ON") : TEXT("OFF"), C->Bodies.Num(), C->GetMass());
	}
}

static void CmdCam(const TArray<FString>& A, UWorld* W)
{
	if (!W || A.Num() < 5)
	{
		UE_LOG(LogBRHumanAsset, Warning, TEXT("usage: br.human.Cam x y z pitch yaw [fov]"));
		return;
	}
	if (!GCam.IsValid())
	{
		FActorSpawnParameters P;
		P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		GCam = W->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, P);
	}
	ACameraActor* Cam = GCam.Get();
	Cam->SetActorLocationAndRotation(FVector(FCString::Atof(*A[0]), FCString::Atof(*A[1]), FCString::Atof(*A[2])),
	                                 FRotator(FCString::Atof(*A[3]), FCString::Atof(*A[4]), 0));
	Cam->GetCameraComponent()->SetFieldOfView(A.Num() > 5 ? FCString::Atof(*A[5]) : 40.f);
	Cam->GetCameraComponent()->bConstrainAspectRatio = false;
	if (APlayerController* PC = UGameplayStatics::GetPlayerController(W, 0))
	{
		PC->SetViewTargetWithBlend(Cam, 0.f);
	}
	UE_LOG(LogBRHumanAsset, Display, TEXT("BRH cam at %s rot %s"), *Cam->GetActorLocation().ToString(), *Cam->GetActorRotation().ToString());
}

static void CmdTrace(const TArray<FString>& A, UWorld* W)
{
	if (!W || A.Num() < 6)
	{
		return;
	}
	const FVector F(FCString::Atof(*A[0]), FCString::Atof(*A[1]), FCString::Atof(*A[2]));
	const FVector T(FCString::Atof(*A[3]), FCString::Atof(*A[4]), FCString::Atof(*A[5]));
	FHitResult H;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRHumanTrace), false);
	Q.bReturnPhysicalMaterial = true;
	const bool bHit = W->LineTraceSingleByChannel(H, F, T, ECC_Visibility, Q);
	UE_LOG(LogBRHumanAsset, Display, TEXT("BRH TRACE %s actor=%s comp=%s bone=%s item=%d at=%s dist=%.1f cm physmat=%s"), bHit ? TEXT("HIT") : TEXT("MISS"),
	       H.GetActor() ? *H.GetActor()->GetName() : TEXT("-"), H.GetComponent() ? *H.GetComponent()->GetName() : TEXT("-"), *H.BoneName.ToString(),
	       H.Item, *H.ImpactPoint.ToString(), H.Distance, H.PhysMaterial.IsValid() ? *H.PhysMaterial->GetName() : TEXT("-"));
}

static FTransform RefCS(const FReferenceSkeleton& R, int32 I)
{
	FTransform T = FTransform::Identity;
	while (I != INDEX_NONE)
	{
		T = T * R.GetRefBonePose()[I];
		I = R.GetParentIndex(I);
	}
	return T;
}

static float SignedBend(USkeletalMeshComponent* C, const TCHAR* A, const TCHAR* B, const TCHAR* Cc, const FVector& HingeRefInA)
{
	const FVector PA = C->GetBoneLocation(A), PB = C->GetBoneLocation(B), PC = C->GetBoneLocation(Cc);
	const FVector U = (PB - PA).GetSafeNormal(), V = (PC - PB).GetSafeNormal();
	const FVector Hw = C->GetBoneQuaternion(A).RotateVector(HingeRefInA);
	return FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(FVector::CrossProduct(U, V), Hw), FVector::DotProduct(U, V)));
}

static void CmdReport(const TArray<FString>& A, UWorld* W)
{
	for (int32 I = 0; I < GHumans.Num(); ++I)
	{
		if (!GHumans[I].IsValid())
		{
			continue;
		}
		USkeletalMeshComponent* C = GHumans[I]->GetSkeletalMeshComponent();
		const USkeletalMesh* M = C->GetSkeletalMeshAsset();
		const FReferenceSkeleton& R = M->GetRefSkeleton();
		auto RefHinge = [&](const TCHAR* Up, const TCHAR* Lo, const TCHAR* End, const FVector& Fallback) -> FVector {
			const int32 IA = R.FindBoneIndex(Up), IB = R.FindBoneIndex(Lo), IC = R.FindBoneIndex(End);
			const FTransform TA = RefCS(R, IA), TB = RefCS(R, IB), TC = RefCS(R, IC);
			FVector H = FVector::CrossProduct(TB.GetLocation() - TA.GetLocation(), TC.GetLocation() - TB.GetLocation());
			if (H.Size() < 1.0)
			{
				H = Fallback;
			}
			return TA.GetRotation().UnrotateVector(H.GetSafeNormal());
		};
		// knee: hinge = lateral axis (+X = character's left in mesh space); flexion moves the foot backwards (-Y)
		const FVector KneeH = FVector(1, 0, 0);
		const FTransform TL = RefCS(R, R.FindBoneIndex(TEXT("thigh_l"))), TR = RefCS(R, R.FindBoneIndex(TEXT("thigh_r")));
		const float EL = SignedBend(C, TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"), RefHinge(TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"), KneeH));
		const float ER = SignedBend(C, TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"), RefHinge(TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r"), KneeH));
		const float KL = SignedBend(C, TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TL.GetRotation().UnrotateVector(FVector(-1, 0, 0)));
		const float KR = SignedBend(C, TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r"), TR.GetRotation().UnrotateVector(FVector(-1, 0, 0)));
		UE_LOG(LogBRHumanAsset, Display,
		       TEXT("BRH REPORT %d %s sim=%d bodies=%d mass=%.1f kg pelvis=%s head=%s | elbow L %.0f R %.0f deg, knee L %.0f R %.0f deg (flexion +)"), I,
		       *M->GetName(), C->IsSimulatingPhysics() ? 1 : 0, C->Bodies.Num(), C->GetMass(), *C->GetBoneLocation(TEXT("pelvis")).ToString(),
		       *C->GetBoneLocation(TEXT("head")).ToString(), EL, ER, KL, KR);
		if (A.Num() > 0 && A[0] == TEXT("bodies"))
		{
			for (const FBodyInstance* B : C->Bodies)
			{
				if (B && B->GetBodySetup())
				{
					UE_LOG(LogBRHumanAsset, Display, TEXT("BRH   body %s %.2f kg"), *B->GetBodySetup()->BoneName.ToString(), B->GetBodyMass());
				}
			}
		}
	}
}

static void CmdClear(const TArray<FString>& A, UWorld* W)
{
	for (TWeakObjectPtr<ASkeletalMeshActor>& H : GHumans)
	{
		if (H.IsValid())
		{
			H->Destroy();
		}
	}
	GHumans.Empty();
}

static FAutoConsoleCommandWithWorldAndArgs GSpawn(TEXT("br.human.Spawn"), TEXT("br.human.Spawn <id|all> [x y z] [facingYaw] [anim=idle|none|path] [gap=cm]"),
                                                 FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdSpawn));
static FAutoConsoleCommandWithWorldAndArgs GRag(TEXT("br.human.Ragdoll"), TEXT("br.human.Ragdoll <all|index> [1|0] [impulse=x,y,z]"),
                                               FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdRagdoll));
static FAutoConsoleCommandWithWorldAndArgs GCamCmd(TEXT("br.human.Cam"), TEXT("br.human.Cam x y z pitch yaw [fov]"),
                                                  FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdCam));
static FAutoConsoleCommandWithWorldAndArgs GTrace(TEXT("br.human.Trace"), TEXT("br.human.Trace fx fy fz tx ty tz (ECC_Visibility)"),
                                                 FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdTrace));
static FAutoConsoleCommandWithWorldAndArgs GReport(TEXT("br.human.Report"), TEXT("br.human.Report [bodies]"),
                                                  FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdReport));
static FAutoConsoleCommandWithWorldAndArgs GClear(TEXT("br.human.Clear"), TEXT("br.human.Clear"), FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdClear));
// camera / shots relative to a spawned human (index from br.human.Spawn order)
static ASkeletalMeshActor* Human(const FString& Idx)
{
	const int32 I = FCString::Atoi(*Idx);
	return GHumans.IsValidIndex(I) && GHumans[I].IsValid() ? GHumans[I].Get() : nullptr;
}

// br.human.CamAt <index> <dist cm> <azimuth deg (0 = in front of the face)> <eye height cm> <look bone> [fov]
static void CmdCamAt(const TArray<FString>& A, UWorld* W)
{
	ASkeletalMeshActor* H = A.Num() >= 5 ? Human(A[0]) : nullptr;
	if (!W || !H)
	{
		UE_LOG(LogBRHumanAsset, Warning, TEXT("usage: br.human.CamAt <index> <dist> <azimuth> <eyeHeight> <lookBone> [fov]"));
		return;
	}
	USkeletalMeshComponent* C = H->GetSkeletalMeshComponent();
	const FVector Look = C->GetBoneLocation(FName(*A[4]));
	const FVector Fwd = H->GetActorRotation().RotateVector(FVector(0, 1, 0));   // mesh faces +Y
	const FVector Dir = Fwd.RotateAngleAxis(FCString::Atof(*A[2]), FVector::UpVector);
	FVector Eye = Look + Dir * FCString::Atof(*A[1]);
	// eye height: cm above the actor's feet, or "<n>r" = n cm above the look bone
	Eye.Z = A[3].EndsWith(TEXT("r")) ? Look.Z + FCString::Atof(*A[3].LeftChop(1)) : H->GetActorLocation().Z + FCString::Atof(*A[3]);
	const FRotator R = (Look - Eye).Rotation();
	TArray<FString> B = {FString::SanitizeFloat(Eye.X), FString::SanitizeFloat(Eye.Y), FString::SanitizeFloat(Eye.Z), FString::SanitizeFloat(R.Pitch),
	                     FString::SanitizeFloat(R.Yaw), A.Num() > 5 ? A[5] : FString(TEXT("40"))};
	CmdCam(B, W);
}

// br.human.TraceBone <index> <bone> [gun] [dist cm]: line trace (ECC_Visibility) from in front of the human to the bone's
// current location and log the hit bone; with a gun id also fires a real bullet along the same line (br.Fire).
static void CmdTraceBone(const TArray<FString>& A, UWorld* W)
{
	ASkeletalMeshActor* H = A.Num() >= 2 ? Human(A[0]) : nullptr;
	if (!W || !H)
	{
		UE_LOG(LogBRHumanAsset, Warning, TEXT("usage: br.human.TraceBone <index> <bone> [gun] [dist]"));
		return;
	}
	USkeletalMeshComponent* C = H->GetSkeletalMeshComponent();
	const FVector T = C->GetBoneLocation(FName(*A[1]));
	const FVector Fwd = H->GetActorRotation().RotateVector(FVector(0, 1, 0));
	const float D = A.Num() > 3 ? FCString::Atof(*A[3]) : 400.f;
	const FVector F = T + Fwd * D;
	const FVector To = T - Fwd * 60.f;
	TArray<FString> B = {FString::SanitizeFloat(F.X), FString::SanitizeFloat(F.Y), FString::SanitizeFloat(F.Z), FString::SanitizeFloat(To.X),
	                     FString::SanitizeFloat(To.Y), FString::SanitizeFloat(To.Z)};
	UE_LOG(LogBRHumanAsset, Display, TEXT("BRH TRACEBONE target %s at %s"), *A[1], *T.ToString());
	CmdTrace(B, W);
	if (A.Num() > 2 && GEngine)
	{
		const FString Cmd = FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *A[2], F.X, F.Y, F.Z, To.X, To.Y, To.Z);
		GEngine->Exec(W, *Cmd);
	}
}
static FAutoConsoleCommandWithWorldAndArgs GCamAt(TEXT("br.human.CamAt"), TEXT("br.human.CamAt <index> <dist> <azimuth> <eyeHeight> <lookBone> [fov]"),
                                                 FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdCamAt));
static FAutoConsoleCommandWithWorldAndArgs GTraceBone(TEXT("br.human.TraceBone"), TEXT("br.human.TraceBone <index> <bone> [gun] [dist]"),
                                                     FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CmdTraceBone));
} // namespace BRHumanAsset
