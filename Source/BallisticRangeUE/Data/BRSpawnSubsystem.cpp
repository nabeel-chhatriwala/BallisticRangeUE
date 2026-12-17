#include "Data/BRSpawnSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE

#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicMesh/MeshNormals.h"
#include "Engine/CollisionProfile.h"
#include "Engine/Engine.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/StringOutputDevice.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Water/BRWaterSubsystem.h"

namespace
{
	const TCHAR* GDefaultLookMaterial = TEXT("/Game/Range/Materials/M_BR_PBR.M_BR_PBR");

	UStaticMesh* BasicShape(const TCHAR* Name)
	{
		return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Engine/BasicShapes/%s.%s"), Name, Name));
	}

	FString InboxDir()
	{
		return FPaths::ProjectSavedDir() / TEXT("BRLive");
	}

	void AppendOutbox(const FString& Text)
	{
		FFileHelper::SaveStringToFile(Text, *(InboxDir() / TEXT("outbox.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
		                              &IFileManager::Get(), FILEWRITE_Append);
	}

	FString TagValue(const AActor* A, const TCHAR* Prefix)
	{
		if (A)
		{
			for (const FName& T : A->Tags)
			{
				FString S = T.ToString();
				if (S.RemoveFromStart(Prefix))
				{
					return S;
				}
			}
		}
		return FString();
	}

	void ApplyLook(UPrimitiveComponent* C, UObject* Outer, const TSharedPtr<FJsonObject>& Look, bool bReplaceBase)
	{
		if (!C || !Look || Look->Values.Num() == 0)
		{
			return;
		}
		const FString Path = BRData::Str(Look, TEXT("material"));
		UMaterialInterface* Base = nullptr;
		if (!Path.IsEmpty())
		{
			Base = LoadObject<UMaterialInterface>(nullptr, *Path);
		}
		else if (bReplaceBase)
		{
			Base = LoadObject<UMaterialInterface>(nullptr, GDefaultLookMaterial);
		}
		const bool bColor = BRData::Get(Look, TEXT("color")).IsValid();
		const FLinearColor Col = BRData::Color(Look, TEXT("color"), FLinearColor(0.3f, 0.3f, 0.3f));
		const TSharedPtr<FJsonObject> Params = BRData::Obj(Look, TEXT("params"));
		for (int32 I = 0; I < FMath::Max(1, C->GetNumMaterials()); ++I)
		{
			UMaterialInterface* Src = Base ? Base : C->GetMaterial(I);
			if (!Src)
			{
				continue;
			}
			UMaterialInstanceDynamic* Mid = UMaterialInstanceDynamic::Create(Src, Outer);
			if (bColor)
			{
				Mid->SetVectorParameterValue(TEXT("BaseColor"), Col);
				Mid->SetVectorParameterValue(TEXT("BaseTint"), Col);
				Mid->SetVectorParameterValue(TEXT("Tint"), Col);
				Mid->SetVectorParameterValue(TEXT("Color"), Col);
			}
			if (BRData::Get(Look, TEXT("roughness")))
			{
				Mid->SetScalarParameterValue(TEXT("Roughness"), BRData::Num(Look, TEXT("roughness"), 0.5));
			}
			if (BRData::Get(Look, TEXT("metallic")))
			{
				Mid->SetScalarParameterValue(TEXT("Metallic"), BRData::Num(Look, TEXT("metallic"), 0.0));
			}
			if (Params)
			{
				for (const auto& KV : Params->Values)
				{
					if (KV.Value->Type == EJson::Number)
					{
						Mid->SetScalarParameterValue(FName(*KV.Key), KV.Value->AsNumber());
					}
					else
					{
						Mid->SetVectorParameterValue(FName(*KV.Key), BRData::Color(Params, FString(*KV.Key), FLinearColor::White));
					}
				}
			}
			C->SetMaterial(I, Mid);
		}
	}

	UBRSpawnSubsystem* SpawnSys(UWorld* W)
	{
		return W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	}

	void Cmd(const TArray<FString>& Args, UWorld* W, FOutputDevice& Ar, const TCHAR* Name)
	{
		if (UBRSpawnSubsystem* S = SpawnSys(W))
		{
			S->RunCommand(Name, Args, Ar);
		}
		else
		{
			Ar.Log(TEXT("br: no game world"));
		}
	}

	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRSpawn(TEXT("br.Spawn"),
		TEXT("br.Spawn <id> [dist=m] [at=x,y,z] [count=N] [spacing=m] [yaw=deg] [radius= height= size= scale= mesh= gen= color= rough= metal= mass= physics= material= wall= behaviour= | dotted.path=value]"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("spawn")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRDespawn(TEXT("br.Despawn"), TEXT("br.Despawn [last|all|layout|<id>]"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("despawn")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRRespawn(TEXT("br.Respawn"), TEXT("Restore every spawned object (like key H)"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("respawn")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRReload(TEXT("br.Reload"), TEXT("br.Reload [respawn]: reload Config/BRData"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("reload")); }));
	FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRList(TEXT("br.List"), TEXT("List spawnables, materials, behaviours, generators"),
		FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar) { Cmd(A, W, Ar, TEXT("list")); }));
}

// ─── spawning ───────────────────────────────────────────────────────────────────────────────────────────────────────
AActor* UBRSpawnSubsystem::Spawn(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Overrides, bool bSnapGround, bool bLayout, FString* OutInfo)
{
	AActor* A = SpawnInternal(Id, Xf, Overrides, bSnapGround, OutInfo);
	if (A)
	{
		FRecord R;
		R.Id = Id;
		R.Xf = Xf;
		R.Overrides = Overrides;
		R.bSnap = bSnapGround;
		R.bLayout = bLayout;
		R.Actor = A;
		Records.Add(MoveTemp(R));
	}
	return A;
}

void UBRSpawnSubsystem::AddSpecTagsAndBehaviours(AActor* A, FName Id, const TSharedPtr<FJsonObject>& Spec, const FBRMaterialDef& Mat)
{
	A->Tags.Add(TEXT("BRSpawned"));
	A->Tags.Add(FName(*FString::Printf(TEXT("BRSpawn=%s"), *Id.ToString())));
	A->Tags.Add(FName(*FString::Printf(TEXT("BRMat=%s"), *Mat.Id.ToString())));
	if (!BRData::Bool(Spec, TEXT("destructible"), true))
	{
		A->Tags.Add(TEXT("BRNoDestruct"));
	}
	const TArray<TSharedPtr<FJsonValue>>* Tags = nullptr;
	if (Spec->TryGetArrayField(TEXT("tags"), Tags))
	{
		for (const TSharedPtr<FJsonValue>& T : *Tags)
		{
			A->Tags.AddUnique(FName(*T->AsString()));
		}
	}
	const TArray<TSharedPtr<FJsonValue>>* Behaviours = nullptr;
	if (Spec->TryGetArrayField(TEXT("behaviours"), Behaviours))
	{
		for (const TSharedPtr<FJsonValue>& B : *Behaviours)
		{
			BRBehaviours::AddTo(A, B, Spec);
		}
	}
}

AActor* UBRSpawnSubsystem::SpawnClassActor(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Spec, const FBRMaterialDef& Mat, bool bSnap, FString* OutInfo)
{
	UWorld* World = GetWorld();
	const FString ClassName = BRData::Str(Spec, TEXT("shape.class"));
	UClass* Cls = nullptr;
	if (ClassName.StartsWith(TEXT("/")))
	{
		Cls = LoadClass<AActor>(nullptr, *ClassName);
	}
	else if (!ClassName.IsEmpty())
	{
		Cls = FindFirstObject<UClass>(*ClassName, EFindFirstObjectOptions::NativeFirst);
		if (!Cls)
		{
			Cls = FindFirstObject<UClass>(*(TEXT("BR") + ClassName), EFindFirstObjectOptions::NativeFirst);
		}
	}
	if (!World || !Cls || !Cls->IsChildOf(AActor::StaticClass()))
	{
		if (OutInfo) *OutInfo = FString::Printf(TEXT("%s: actor class '%s' not found"), *Id.ToString(), *ClassName);
		return nullptr;
	}
	AActor* A = World->SpawnActorDeferred<AActor>(Cls, Xf, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!A)
	{
		return nullptr;
	}
	if (IBRSpawnConfigurable* Cfg = Cast<IBRSpawnConfigurable>(A))
	{
		Cfg->ConfigureFromSpec(Id, Spec);
	}
	A->FinishSpawning(Xf);
	if (bSnap && BRData::Bool(Spec, TEXT("snap"), true))
	{
		// stand it on the ground: the bounds' bottom on the first surface below (ignoring itself)
		FVector Origin, Extent;
		A->GetActorBounds(true, Origin, Extent);
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRSpawnSnapClass), true, A);
		FHitResult Hit;
		const FVector L = A->GetActorLocation();
		if (World->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 150), L - FVector(0, 0, 50000), ECC_Visibility, Q) ||
		    World->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 30000), L - FVector(0, 0, 50000), ECC_Visibility, Q))
		{
			const double Bottom = Origin.Z - Extent.Z;
			A->SetActorLocation(L + FVector(0, 0, Hit.ImpactPoint.Z - Bottom + 0.5));
		}
	}
	AddSpecTagsAndBehaviours(A, Id, Spec, Mat);
	if (OutInfo)
	{
		*OutInfo = FString::Printf(TEXT("spawned %s (%s) at %s"), *Id.ToString(), *Cls->GetName(), *A->GetActorLocation().ToCompactString());
	}
	UE_LOG(LogBRData, Log, TEXT("%s"), OutInfo ? **OutInfo : *Id.ToString());
	return A;
}

AActor* UBRSpawnSubsystem::SpawnInternal(FName Id, const FTransform& Xf, const TSharedPtr<FJsonObject>& Overrides, bool bSnap, FString* OutInfo)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(BRSpawn_SpawnInternal);   // W12 STUTTER (Insights attribution only)
	UWorld* World = GetWorld();
	const FBRSpawnDef* Def = BRData::FindSpawnable(Id);
	if (!World || !Def)
	{
		if (OutInfo) *OutInfo = FString::Printf(TEXT("unknown spawnable '%s' (br.List)"), *Id.ToString());
		return nullptr;
	}
	const TSharedPtr<FJsonObject> Spec = BRData::Merge(Def->Json, Overrides);
	const FBRMaterialDef& Mat = BRData::ResolveMaterial(FName(*BRData::Str(Spec, TEXT("material"))), EBRDestMat::Plastic);
	const TSharedPtr<FJsonObject> Look = BRData::Merge(BRData::Obj(Mat.Json, TEXT("look")), BRData::Obj(Spec, TEXT("look")));

	// WAVE 4: actor classes (human targets ...) configure themselves from the spec
	if (BRData::Str(Spec, TEXT("shape.type")).ToLower() == TEXT("class"))
	{
		return SpawnClassActor(Id, Xf, Spec, Mat, bSnap, OutInfo);
	}

	FActorSpawnParameters P;
	P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	P.Name = MakeUniqueObjectName(World->PersistentLevel, AActor::StaticClass(), FName(*FString::Printf(TEXT("BR_%s"), *Id.ToString())));
	AActor* A = World->SpawnActor<AActor>(AActor::StaticClass(), Xf, P);
	if (!A)
	{
		return nullptr;
	}

	const FString ShapeType = BRData::Str(Spec, TEXT("shape.type"), TEXT("sphere")).ToLower();
	const FVector Extra = BRData::Vec(Spec, TEXT("shape.scale"), FVector::OneVector);
	double Volume = 0.0, Area = 0.0;   // cm3, cm2 (outer)
	UPrimitiveComponent* Comp = nullptr;
	bool bBaseReplace = true;
	FVector CompScale = FVector::OneVector;   // applied after the actor transform (SetActorTransform resets the root scale)

	if (ShapeType == TEXT("generator"))
	{
		const FString GenName = BRData::Str(Spec, TEXT("shape.name"));
		const BRGenerators::FFn* Gen = BRGenerators::Find(GenName);
		FBRGenerated G;
		if (!Gen || !(*Gen)(World, BRData::Obj(Spec, TEXT("shape")), ++SpawnSerial, G) || G.Mesh.TriangleCount() == 0)
		{
			if (OutInfo) *OutInfo = FString::Printf(TEXT("generator '%s' missing or failed (known: %s)"), *GenName, *FString::Join(BRGenerators::Names(), TEXT(", ")));
			A->Destroy();
			return nullptr;
		}
		if (!G.Mesh.HasAttributes())
		{
			G.Mesh.EnableAttributes();
			UE::Geometry::FMeshNormals::InitializeOverlayToPerVertexNormals(G.Mesh.Attributes()->PrimaryNormals(), false);
		}
		const UE::Geometry::FAxisAlignedBox3d B = G.Mesh.GetBounds();
		Volume = G.VolumeCm3 > 0.f ? G.VolumeCm3 : B.Volume() * 0.55;
		Area = 2.0 * (B.Width() * B.Height() + B.Height() * B.Depth() + B.Depth() * B.Width()) * 0.8;
		UDynamicMeshComponent* D = NewObject<UDynamicMeshComponent>(A, TEXT("Body"));
		FKAggregateGeom Agg;
		if (G.ConvexHulls.Num() == 0)
		{
			TArray<FVector> Pts;
			const int32 Stride = FMath::Max(1, G.Mesh.MaxVertexID() / 400);
			for (int32 V = 0; V < G.Mesh.MaxVertexID(); V += Stride)
			{
				if (G.Mesh.IsVertex(V))
				{
					Pts.Add(FVector(G.Mesh.GetVertex(V)));
				}
			}
			G.ConvexHulls.Add(MoveTemp(Pts));
		}
		for (TArray<FVector>& H : G.ConvexHulls)
		{
			FKConvexElem E;
			E.VertexData = MoveTemp(H);
			E.UpdateElemBox();
			Agg.ConvexElems.Add(MoveTemp(E));
		}
		// normal maps need tangents: computed on demand unless the generator supplied its own
		const bool bHasTangents = G.Mesh.HasAttributes() && G.Mesh.Attributes()->HasTangentSpace();
		D->SetMesh(MoveTemp(G.Mesh));
		D->SetTangentsType(bHasTangents ? EDynamicMeshComponentTangentsMode::ExternallyProvided : EDynamicMeshComponentTangentsMode::AutoCalculated);
		D->CollisionType = ECollisionTraceFlag::CTF_UseDefault;
		D->bEnableComplexCollision = true;
		D->SetSimpleCollisionShapes(Agg, false);
		for (int32 I = 0; I < G.Materials.Num(); ++I)
		{
			D->SetMaterial(I, G.Materials[I]);
		}
		Comp = D;
		bBaseReplace = false;
	}
	else
	{
		UStaticMesh* Mesh = nullptr;
		FVector Scale = Extra;
		if (ShapeType == TEXT("mesh"))
		{
			Mesh = LoadObject<UStaticMesh>(nullptr, *BRData::Str(Spec, TEXT("shape.path")));
			if (Mesh)
			{
				const FVector S = Mesh->GetBoundingBox().GetSize() * Scale;
				Volume = S.X * S.Y * S.Z * BRData::Num(Spec, TEXT("shape.fill"), 0.5);
				Area = 2.0 * (S.X * S.Y + S.Y * S.Z + S.Z * S.X) * 0.7;
			}
			bBaseReplace = false;
		}
		else if (ShapeType == TEXT("box"))
		{
			Mesh = BasicShape(TEXT("Cube"));
			const FVector S = BRData::Vec(Spec, TEXT("shape.sizeCm"), FVector(50.0)) * Extra;
			Scale = S / 100.0;
			Volume = S.X * S.Y * S.Z;
			Area = 2.0 * (S.X * S.Y + S.Y * S.Z + S.Z * S.X);
		}
		else if (ShapeType == TEXT("cylinder"))
		{
			Mesh = BasicShape(TEXT("Cylinder"));
			const double R = BRData::Num(Spec, TEXT("shape.radiusCm"), 25.0) * Extra.X;
			const double H = BRData::Num(Spec, TEXT("shape.heightCm"), 80.0) * Extra.Z;
			Scale = FVector(R / 50.0, R / 50.0, H / 100.0);
			Volume = PI * R * R * H;
			Area = 2.0 * PI * R * R + 2.0 * PI * R * H;
		}
		else
		{
			Mesh = BasicShape(TEXT("Sphere"));
			const double R = BRData::Num(Spec, TEXT("shape.radiusCm"), 25.0) * Extra.X;
			Scale = FVector(R / 50.0);
			Volume = 4.0 / 3.0 * PI * R * R * R;
			Area = 4.0 * PI * R * R;
		}
		if (!Mesh)
		{
			if (OutInfo) *OutInfo = FString::Printf(TEXT("%s: mesh not found (%s)"), *Id.ToString(), *BRData::Str(Spec, TEXT("shape.path")));
			A->Destroy();
			return nullptr;
		}
		UStaticMeshComponent* S = NewObject<UStaticMeshComponent>(A, TEXT("Body"));
		S->SetStaticMesh(Mesh);
		CompScale = Scale;
		Comp = S;
	}

	Comp->SetMobility(EComponentMobility::Movable);
	A->SetRootComponent(Comp);
	A->AddInstanceComponent(Comp);
	if (UDynamicMeshComponent* Dm = Cast<UDynamicMeshComponent>(Comp))
	{
		// wave 3: cached static draw + rigid VSM caching (edits rebuild the proxy anyway); before registration
		UBRDestructionSubsystem::SetupDrawPath(Dm, false);
	}
	Comp->RegisterComponent();
	A->SetActorTransform(Xf);
	Comp->SetRelativeScale3D(CompScale * Xf.GetScale3D());
	ApplyLook(Comp, A, Look, bBaseReplace);

	// mass: explicit, shell (area x wall) or solid (volume x density)
	const double WallCm = BRData::Num(Spec, TEXT("hollow.wallCm"), 0.0);
	double MassKg = BRData::Num(Spec, TEXT("physics.massKg"), 0.0);
	if (MassKg <= 0.0)
	{
		MassKg = (WallCm > 0.0 ? Area * 1e-4 * WallCm * 1e-2 : Volume * 1e-6) * Mat.DensityKgM3;
	}
	MassKg = FMath::Max(MassKg, 0.01);
	const bool bSim = BRData::Str(Spec, TEXT("physics.mode"), TEXT("simulate")).ToLower() == TEXT("simulate");
	Comp->SetCollisionProfileName(bSim ? UCollisionProfile::PhysicsActor_ProfileName : UCollisionProfile::BlockAll_ProfileName);
	Comp->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
	if (UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(Comp))
	{
		D->UpdateCollision(false);
	}

	// stand it on the ground: lift so the bounds' bottom touches the first surface below
	if (bSnap)
	{
		Comp->UpdateBounds();
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRSpawnSnap), true, A);
		FHitResult Hit;
		const FVector L = A->GetActorLocation();
		// first from just above (under roofs / tables), then from high up (start point below a slope / inside a berm)
		bool bHit = World->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 150), L - FVector(0, 0, 50000), ECC_Visibility, Q);
		if (!bHit)
		{
			bHit = World->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 30000), L - FVector(0, 0, 50000), ECC_Visibility, Q);
		}
		const double Bottom = Comp->Bounds.Origin.Z - Comp->Bounds.BoxExtent.Z;
		if (bHit)
		{
			A->SetActorLocation(L + FVector(0, 0, Hit.ImpactPoint.Z - Bottom + 0.3));
		}
		UE_LOG(LogBRData, Verbose, TEXT("snap %s: from %s bottom %.1f -> %s z %.1f"), *Id.ToString(), *L.ToCompactString(), Bottom,
		       bHit && Hit.GetActor() ? *Hit.GetActor()->GetName() : TEXT("NO GROUND"), bHit ? Hit.ImpactPoint.Z : 0.0);
		if (!bHit)
		{
			UE_LOG(LogBRData, Warning, TEXT("spawn %s: no ground below %s"), *Id.ToString(), *L.ToCompactString());
		}
	}

	Comp->SetMassOverrideInKg(NAME_None, static_cast<float>(MassKg), true);
	Comp->SetLinearDamping(BRData::Num(Spec, TEXT("physics.linearDamping"), 0.02));
	Comp->SetAngularDamping(BRData::Num(Spec, TEXT("physics.angularDamping"), 0.05));
	Comp->SetSimulatePhysics(bSim);

	AddSpecTagsAndBehaviours(A, Id, Spec, Mat);
	const double RelDensity = MassKg / FMath::Max(1e-6, Volume * 1e-6 * 1000.0);
	if (bSim && BRData::Bool(Spec, TEXT("floats"), true))
	{
		if (UBRWaterSubsystem* W = World->GetSubsystem<UBRWaterSubsystem>())
		{
			W->RegisterFloater(Comp, static_cast<float>(RelDensity));
		}
	}
	if (OutInfo)
	{
		*OutInfo = FString::Printf(TEXT("spawned %s (%s, %s, %.2f kg, rel. density %.2f) at %s"), *Id.ToString(), *Mat.Id.ToString(),
		                           bSim ? TEXT("physics") : TEXT("static"), MassKg, RelDensity, *A->GetActorLocation().ToCompactString());
	}
	UE_LOG(LogBRData, Log, TEXT("%s"), OutInfo ? **OutInfo : *Id.ToString());
	return A;
}

AActor* UBRSpawnSubsystem::SpawnInView(FName Id, float DistM, const TSharedPtr<FJsonObject>& Overrides, float SideOffsetM, FString* OutInfo)
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		if (OutInfo) *OutInfo = TEXT("no player");
		return nullptr;
	}
	FVector Eye;
	FRotator Rot;
	PC->GetPlayerViewPoint(Eye, Rot);
	UE_LOG(LogBRData, Verbose, TEXT("spawn view: eye %s rot %s"), *Eye.ToCompactString(), *Rot.ToCompactString());
	const FVector Dir = Rot.Vector();
	FVector Pos = Eye + Dir * DistM * 100.0;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRSpawnView), true, PC->GetPawn());
	FHitResult Hit;
	if (World->LineTraceSingleByChannel(Hit, Eye, Pos, ECC_Visibility, Q))
	{
		Pos = Hit.ImpactPoint - Dir * 60.0;
	}
	const FVector Right = FVector::CrossProduct(FVector::UpVector, FVector(Dir.X, Dir.Y, 0.0).GetSafeNormal());
	Pos += Right * SideOffsetM * 100.0;
	const FTransform Xf(FRotator(0.0, Rot.Yaw + 180.0, 0.0), Pos);
	return Spawn(Id, Xf, Overrides, true, false, OutInfo);
}

void UBRSpawnSubsystem::SpawnLayout()
{
	for (int32 I = Records.Num() - 1; I >= 0; --I)
	{
		if (Records[I].bLayout)
		{
			if (AActor* A = Records[I].Actor.Get())
			{
				A->Destroy();
			}
			Records.RemoveAt(I);
		}
	}
	int32 N = 0;
	// W14 CORE: the map profile's "layout" (file names under Layout/; no key = every file, today's Range_Main behaviour)
	const FBRMapProfile& Prof = BRMap::Profile(GetWorld());
	int32 NSkipped = 0;
	for (const BRData::FPlacement& Pl : BRData::Layout())
	{
		if (!Prof.bLayoutAll && !Prof.LayoutFiles.ContainsByPredicate([&Pl](const FString& F) { return FPaths::GetCleanFilename(Pl.SourceFile).Equals(F, ESearchCase::IgnoreCase); }))
		{
			++NSkipped;
			continue;
		}
		FString Info;
		if (Spawn(Pl.Id, FTransform(FRotator(0.0, Pl.YawDeg, 0.0), Pl.PosCm), Pl.Overrides, Pl.bSnapGround, true, &Info))
		{
			++N;
		}
		else
		{
			UE_LOG(LogBRData, Warning, TEXT("layout %s: %s"), *Pl.SourceFile, *Info);
		}
	}
	UE_LOG(LogBRData, Log, TEXT("layout: %d / %d objects spawned"), N, BRData::Layout().Num() - NSkipped);
	if (NSkipped > 0)
	{
		UE_LOG(LogBRData, Log, TEXT("layout: W14 CORE map %s: %d placements of files not in the profile's layout list [%s] skipped"), *Prof.ShortName, NSkipped,
		       *FString::Join(Prof.LayoutFiles, TEXT(",")));
	}
}

// W11 STUTTER: key H respawned the 7 humans in ONE frame: 40-84 ms of actor construction each (sections, MetaHuman face
// rig init, vitals / wound / blood components) = 415 ms + the destroys, an 806 ms frame (Insights, wave 11 baseline). The
// humans now come back one per frame over the next ~7 frames (everything else still respawns at once).
// br.spawn.StaggerHumans 0 = all in the same frame (old behaviour).
static TAutoConsoleVariable<int32> CVarSpawnStaggerHumans(TEXT("br.spawn.StaggerHumans"), 1,
	TEXT("W11 STUTTER: 1 = ResetAll (key H) respawns human records one per frame (spreads a ~0.4-0.8 s hitch); 0 = all at once (old)."));
static TAutoConsoleVariable<float> CVarSpawnStaggerBudgetMs(TEXT("br.spawn.StaggerBudgetMs"), 12.f,
	TEXT("W11 STUTTER: game-thread budget per frame for staggered human respawns (at least one per frame)."));

// W12 STUTTER: the reset frame was still 160 ms (w12_p1 Insights): the 25 respawned dynamic-mesh objects cook their collision
// in it (57 Create Physics Meshes = 57 ms: trimesh + convex per object, ~6 ms each) plus their mesh build / spawn, next to the
// destruction / coverage / boom / water / dig / blood resets. With br.spawn.StaggerAll 1 every record comes back from the next
// frame on, br.spawn.StaggerBudgetMs per frame (at least one): the objects first in record order (a melon after its table,
// as before), then the humans (W11 order: they stand on respawned objects), never a human in an object frame.
// br.spawn.StaggerAll 0 = the objects respawn in the reset frame (W11).
static TAutoConsoleVariable<int32> CVarSpawnStaggerAll(TEXT("br.spawn.StaggerAll"), 1,
	TEXT("W12 STUTTER: 1 = ResetAll (key H) respawns the non-human records from the next frame on too (br.spawn.StaggerBudgetMs per frame, objects before humans); 0 = objects in the reset frame (W11). Needs br.spawn.StaggerHumans 1."));

extern bool GBRHumanSplitSpawn;   // W12 STUTTER (Human/BRHumanTarget.cpp): the next human builds over two frames
extern int32 GBRHumanBuildsInFlight;   // W12 STUTTER (Human/BRHumanTarget.cpp): staggered humans still building their components
extern uint64 GBRHumanBuildLastStepFrame;
static uint64 GBRSpawnResetFrame = 0;   // W12 STUTTER: frame of the last ResetAll (nothing respawns in that frame)
static uint64 GBRSpawnLastSplitFrame = 0;   // W12 STUTTER: frame of the last split human spawn (its second half runs next frame)

static bool BRSpawnIsHumanRecord(FName Id, const AActor* A)
{
	return Id.ToString().StartsWith(TEXT("human"), ESearchCase::IgnoreCase) || (A && A->ActorHasTag(TEXT("BRHuman")));
}

// W11 FLOAT: the reset destroyed and respawned record by record, and each respawn snaps to the ground with a Visibility
// trace: a melon_table respawned onto its OWN old watermelon (the next record, still there) and stood 1.1 m in the air
// from the start of every session (the mode start runs this reset right after the layout spawn). Every old actor goes first.
static TAutoConsoleVariable<int32> CVarBRSpawnResetDestroyFirst(TEXT("br.spawn.ResetDestroyFirst"), 1, TEXT("W11 FLOAT: 1 (default) = a spawn reset destroys every record's actor before respawning (the ground snap cannot land on an old object); 0 = record by record (old)."));

void UBRSpawnSubsystem::ResetAll()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(BRSpawn_ResetAll);   // W12 STUTTER (Insights attribution only)
	const bool bStagger = CVarSpawnStaggerHumans.GetValueOnGameThread() != 0;
	const bool bStaggerAll = bStagger && CVarSpawnStaggerAll.GetValueOnGameThread() != 0;   // W12 STUTTER
	GBRSpawnResetFrame = GFrameCounter;   // W12 STUTTER: the first human comes back in the next frame
	TArray<bool> HumanRec;   // W11 STUTTER: decided before the actors go (the tag check needs them)
	HumanRec.SetNumZeroed(Records.Num());
	for (int32 I = 0; I < Records.Num(); ++I)
	{
		HumanRec[I] = bStagger && BRSpawnIsHumanRecord(Records[I].Id, Records[I].Actor.Get());
	}
	const bool bDestroyFirst = CVarBRSpawnResetDestroyFirst.GetValueOnGameThread() != 0;
	if (bDestroyFirst)
	{
		for (FRecord& R : Records)
		{
			if (AActor* A = R.Actor.Get())
			{
				A->Destroy();
			}
			R.Actor.Reset();
		}
	}
	for (int32 I = 0; I < Records.Num(); ++I)
	{
		FRecord& R = Records[I];
		if (AActor* A = R.Actor.Get())
		{
			A->Destroy();
		}
		if (HumanRec[I] || bStaggerAll)
		{
			R.Actor = nullptr;
			R.bPendingRespawn = true;   // W11 STUTTER: PumpPendingRespawns (Tick) brings it back
			R.bPendingHuman = HumanRec[I];   // W12 STUTTER: objects (bStaggerAll) come back before the humans
			bAnyPendingRespawn = true;
			if (GEngine)
			{
				// no GC before the humans are back: it would free their meshes / MetaHuman faces / grooms (only the old actors
				// referenced them) and every staggered respawn would load them again synchronously (~0.55 s each, measured)
				GEngine->DelayGarbageCollection();
			}
			continue;
		}
		R.bPendingRespawn = false;
		R.bPendingHuman = false;
		R.Actor = SpawnInternal(R.Id, R.Xf, R.Overrides, R.bSnap, nullptr);
	}
	for (const TWeakObjectPtr<AActor>& W : Attached)
	{
		TArray<UBRBehaviour*> Bs;
		GetBehaviours(W.Get(), Bs);
		for (UBRBehaviour* B : Bs)
		{
			B->OnReset();
		}
	}
}

void UBRSpawnSubsystem::PumpPendingRespawns()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(BRSpawn_PumpPendingRespawns);   // W12 STUTTER (Insights attribution only)
	// W12 STUTTER: not in the reset frame itself (it already carries the destroys and the destruction / coverage / boom / water /
	// dig / blood resets), objects before humans (see br.spawn.StaggerAll), and with split spawns a human at most every other
	// frame (the previous human's second half runs in the frame after it)
	const IConsoleVariable* SplitVar = IConsoleManager::Get().FindConsoleVariable(TEXT("br.human.SplitSpawn"));
	const bool bSplit = SplitVar && SplitVar->GetInt() != 0;
	if (GFrameCounter == GBRSpawnResetFrame)
	{
		if (GEngine)
		{
			GEngine->DelayGarbageCollection();
		}
		return;
	}
	bool bObjectsPending = false;
	for (const FRecord& R : Records)
	{
		if (R.bPendingRespawn && !R.bPendingHuman)
		{
			bObjectsPending = true;
			break;
		}
	}
	const double T0 = FPlatformTime::Seconds();
	const double BudgetS = FMath::Max(0.0, static_cast<double>(CVarSpawnStaggerBudgetMs.GetValueOnGameThread())) / 1000.0;
	int32 N = 0;
	for (FRecord& R : Records)
	{
		if (!R.bPendingRespawn || (bObjectsPending && R.bPendingHuman))
		{
			continue;
		}
		if (N > 0 && (R.bPendingHuman || FPlatformTime::Seconds() - T0 >= BudgetS))
		{
			break;   // the next frame takes the rest (a human never shares a frame with another respawn)
		}
		if (R.bPendingHuman && bSplit && (GFrameCounter - GBRSpawnLastSplitFrame < 2 || (GBRHumanBuildsInFlight > 0 && GFrameCounter - GBRHumanBuildLastStepFrame < 60)))
		{
			break;   // the previous human's second half runs in this frame / its components are still being built (W12 STUTTER)
		}
		const bool bHuman = R.bPendingHuman;
		R.bPendingRespawn = false;
		R.bPendingHuman = false;
		if (!R.Actor.IsValid())
		{
			GBRHumanSplitSpawn = bSplit && bHuman;   // W12 STUTTER: consumed by ABRHumanTarget::BeginPlay
			R.Actor = SpawnInternal(R.Id, R.Xf, R.Overrides, R.bSnap, nullptr);
			GBRHumanSplitSpawn = false;
			if (bSplit && bHuman)
			{
				GBRSpawnLastSplitFrame = GFrameCounter;
			}
		}
		++N;
		if (bHuman)
		{
			break;   // one human per frame
		}
	}
	bool bLeft = false;
	for (const FRecord& R : Records)
	{
		bLeft |= R.bPendingRespawn;
	}
	bAnyPendingRespawn = bLeft;
	if (bLeft && GEngine)
	{
		GEngine->DelayGarbageCollection();   // still records to come back: keep their assets (see ResetAll)
	}
}

int32 UBRSpawnSubsystem::Despawn(const FString& What)
{
	int32 N = 0;
	const FString W = What.IsEmpty() ? TEXT("last") : What.ToLower();
	for (int32 I = Records.Num() - 1; I >= 0; --I)
	{
		FRecord& R = Records[I];
		const bool bMatch = W == TEXT("all") ? !R.bLayout
		                  : W == TEXT("layout") ? R.bLayout
		                  : W == TEXT("last") ? (!R.bLayout && N == 0)
		                  : R.Id.ToString().ToLower() == W;
		if (bMatch)
		{
			if (AActor* A = R.Actor.Get())
			{
				A->Destroy();
			}
			Records.RemoveAt(I);
			++N;
		}
	}
	return N;
}

bool UBRSpawnSubsystem::DespawnActor(AActor* A, bool bDestroy)
{
	if (!A)
	{
		return false;
	}
	const int32 N = Records.RemoveAll([A](const FRecord& R) { return R.Actor.Get() == A; });
	if (bDestroy)
	{
		A->Destroy();
	}
	return N > 0;
}

// ─── level actors: attach rules ─────────────────────────────────────────────────────────────────────────────────────
void UBRSpawnSubsystem::ApplyAttachRules()
{
	for (const TWeakObjectPtr<AActor>& W : Attached)
	{
		if (AActor* A = W.Get())
		{
			TArray<UBRBehaviour*> Bs;
			GetBehaviours(A, Bs);
			for (UBRBehaviour* B : Bs)
			{
				B->DestroyComponent();
			}
			A->Tags.RemoveAll([](const FName& T) { return T.ToString().StartsWith(TEXT("BRMat=")) || T == FName(TEXT("BRAttached")); });
		}
	}
	Attached.Reset();
	const TArray<BRData::FAttachRule>& Rules = BRData::AttachRules();
	if (Rules.Num() == 0 || !GetWorld())
	{
		return;
	}
	int32 N = 0;
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		AActor* A = *It;
		if (A->ActorHasTag(TEXT("BRSpawned")))
		{
			continue;
		}
		bool bInstanced = false;
		FString Names = A->GetName().ToLower();
#if WITH_EDITOR
		Names += TEXT(" ") + A->GetActorLabel().ToLower();
#endif
		TArray<UStaticMeshComponent*> Smcs;
		A->GetComponents(Smcs);
		for (UStaticMeshComponent* C : Smcs)
		{
			bInstanced |= C->IsA<UInstancedStaticMeshComponent>();
			if (C->GetStaticMesh())
			{
				Names += TEXT(" ") + C->GetStaticMesh()->GetName().ToLower();
			}
		}
		if (bInstanced || Smcs.Num() == 0)
		{
			continue;   // per-instance behaviours are not supported (one HISM actor = thousands of objects)
		}
		for (const BRData::FAttachRule& R : Rules)
		{
			const bool bHit = R.Match.ContainsByPredicate([&Names](const FString& K) { return Names.Contains(K); });
			if (!bHit)
			{
				continue;
			}
			if (!R.Material.IsNone())
			{
				A->Tags.Add(FName(*FString::Printf(TEXT("BRMat=%s"), *R.Material.ToString())));
			}
			for (const TSharedPtr<FJsonValue>& B : R.Behaviours)
			{
				BRBehaviours::AddTo(A, B, nullptr);
			}
			A->Tags.Add(TEXT("BRAttached"));
			Attached.Add(A);
			++N;
			break;
		}
	}
	UE_LOG(LogBRData, Log, TEXT("attach rules: %d level actors got behaviours / materials"), N);
}

// ─── dispatch ───────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRSpawnSubsystem::GetBehaviours(const AActor* Actor, TArray<UBRBehaviour*>& Out)
{
	Out.Reset();
	if (Actor)
	{
		Actor->GetComponents(Out);
		Out.StableSort([](const UBRBehaviour& A, const UBRBehaviour& B) { return A.Priority > B.Priority; });
	}
}

FBRHitResponse UBRSpawnSubsystem::DispatchBulletHit(const FHitResult& Hit, const FBRDestHit& Bullet, float DistM)
{
	TArray<UBRBehaviour*> Bs;
	GetBehaviours(Hit.GetActor(), Bs);
	for (UBRBehaviour* B : Bs)
	{
		const FBRHitResponse R = B->OnBulletHit(Hit, Bullet, DistM);
		if (R.bHandled)
		{
			return R;
		}
	}
	return FBRHitResponse();
}

void UBRSpawnSubsystem::DispatchBlast(const FVector& PosCm, float TntKg)
{
	const float ReachM = FMath::Min(400.f, BRBlast::RadiusForOverpressure(TntKg, 0.5f));
	TArray<AActor*> Actors;
	for (const FRecord& R : Records)
	{
		if (AActor* A = R.Actor.Get())
		{
			Actors.Add(A);
		}
	}
	for (const TWeakObjectPtr<AActor>& W : Attached)
	{
		if (AActor* A = W.Get())
		{
			Actors.AddUnique(A);
		}
	}
	for (AActor* A : Actors)
	{
		const float D = FVector::Dist(A->GetActorLocation(), PosCm) / 100.f;
		if (D > ReachM)
		{
			continue;
		}
		float Kpa = 0.f, Imp = 0.f;
		BRBlast::Peak(TntKg, D, Kpa, Imp);
		TArray<UBRBehaviour*> Bs;
		GetBehaviours(A, Bs);
		for (UBRBehaviour* B : Bs)
		{
			B->OnBlast(PosCm, TntKg, Kpa, Imp);
		}
	}
}

const FBRMaterialDef* UBRSpawnSubsystem::MaterialOf(const AActor* Actor)
{
	const FString Id = TagValue(Actor, TEXT("BRMat="));
	return Id.IsEmpty() ? nullptr : BRData::FindMaterial(FName(*Id));
}

// ─── tick: level readiness, hot reload, live inbox ──────────────────────────────────────────────────────────────────
void UBRSpawnSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	Age += DeltaTime;
	if (!bReady && Age > 1.5f)
	{
		bool bAll = true;
		for (ULevelStreaming* L : World->GetStreamingLevels())
		{
			if (L && L->ShouldBeLoaded() && !(L->IsLevelLoaded() && L->IsLevelVisible()))
			{
				bAll = false;
			}
		}
		if (bAll || Age > 45.f)
		{
			BRData::EnsureLoaded();
			ApplyAttachRules();
			SpawnLayout();
			bReady = true;
		}
	}
	if (bAnyPendingRespawn)
	{
		PumpPendingRespawns();   // W11 STUTTER
	}
	PollT += DeltaTime;
	if (PollT > 1.0f)
	{
		PollT = 0.f;
		const uint32 F = BRData::PollChanges();
		if (F)
		{
			BRData::Reload();
			if (GEngine)
			{
				GEngine->AddOnScreenDebugMessage(-1, 3.f, FColor(120, 220, 255), FString::Printf(TEXT("BRData reloaded (v%d)"), BRData::Version()));
			}
			if (bReady && (F & BRData::ChAttach))
			{
				ApplyAttachRules();
			}
			if (bReady && (F & BRData::ChLayout))
			{
				SpawnLayout();
			}
		}
	}
	InboxT += DeltaTime;
	if (InboxT > 0.5f)
	{
		InboxT = 0.f;
		PollInbox();
	}
}

void UBRSpawnSubsystem::PollInbox()
{
	const FString Path = InboxDir() / TEXT("inbox.txt");
	if (!IFileManager::Get().FileExists(*Path))
	{
		return;
	}
	TArray<FString> Lines;
	FFileHelper::LoadFileToStringArray(Lines, *Path);
	IFileManager::Get().Delete(*Path, false, true, true);
	for (const FString& L : Lines)
	{
		const FString Line = L.TrimStartAndEnd();
		if (Line.IsEmpty() || Line.StartsWith(TEXT("#")))
		{
			continue;
		}
		FStringOutputDevice Out;
		Out.SetAutoEmitLineTerminator(true);
		bool bOk = false;
		// through the local player's console (viewport commands like HighResShot / quit), else the engine
		if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
		{
			Out += PC->ConsoleCommand(Line, true);
			bOk = true;
		}
		else
		{
			bOk = GEngine && GEngine->Exec(GetWorld(), *Line, Out);
		}
		AppendOutbox(FString::Printf(TEXT("[%s] > %s\n%s%s"), *FDateTime::Now().ToString(TEXT("%H:%M:%S")), *Line,
		                             bOk ? TEXT("") : TEXT("(command not recognised)\n"), *Out));
	}
}

// ─── commands ───────────────────────────────────────────────────────────────────────────────────────────────────────
TSharedPtr<FJsonObject> UBRSpawnSubsystem::ParseOverrides(const TArray<FString>& Args, int32 First, TMap<FString, FString>& OutReserved) const
{
	static const TMap<FString, FString> Alias = {
		{TEXT("radius"), TEXT("shape.radiusCm")}, {TEXT("height"), TEXT("shape.heightCm")}, {TEXT("size"), TEXT("shape.sizeCm")},
		{TEXT("scale"), TEXT("shape.scale")}, {TEXT("color"), TEXT("look.color")}, {TEXT("colour"), TEXT("look.color")},
		{TEXT("rough"), TEXT("look.roughness")}, {TEXT("roughness"), TEXT("look.roughness")}, {TEXT("metal"), TEXT("look.metallic")},
		{TEXT("metallic"), TEXT("look.metallic")}, {TEXT("mass"), TEXT("physics.massKg")}, {TEXT("physics"), TEXT("physics.mode")},
		{TEXT("material"), TEXT("material")}, {TEXT("wall"), TEXT("hollow.wallCm")},
	};
	static const TSet<FString> Reserved = {TEXT("dist"), TEXT("at"), TEXT("count"), TEXT("spacing"), TEXT("yaw"), TEXT("snap")};
	TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
	TArray<TSharedPtr<FJsonValue>> ExtraBehaviours;
	for (int32 I = First; I < Args.Num(); ++I)
	{
		FString K, V;
		if (!Args[I].Split(TEXT("="), &K, &V))
		{
			continue;
		}
		K = K.TrimStartAndEnd();
		const FString Kl = K.ToLower();
		if (Reserved.Contains(Kl))
		{
			OutReserved.Add(Kl, V);
		}
		else if (Kl == TEXT("mesh"))
		{
			BRData::Set(O, TEXT("shape.type"), MakeShared<FJsonValueString>(TEXT("mesh")));
			BRData::Set(O, TEXT("shape.path"), MakeShared<FJsonValueString>(V));
		}
		else if (Kl == TEXT("gen"))
		{
			BRData::Set(O, TEXT("shape.type"), MakeShared<FJsonValueString>(TEXT("generator")));
			BRData::Set(O, TEXT("shape.name"), MakeShared<FJsonValueString>(V));
		}
		else if (Kl == TEXT("behaviour") || Kl == TEXT("behavior"))
		{
			ExtraBehaviours.Add(MakeShared<FJsonValueString>(V));
		}
		else if (Kl == TEXT("color") || Kl == TEXT("colour"))
		{
			BRData::Set(O, TEXT("look.color"), MakeShared<FJsonValueString>(V));
		}
		else if (const FString* Path = Alias.Find(Kl))
		{
			BRData::Set(O, *Path, BRData::ParseLoose(V));
		}
		else
		{
			BRData::Set(O, K, BRData::ParseLoose(V));
		}
	}
	if (ExtraBehaviours.Num() > 0)
	{
		O->SetArrayField(TEXT("_extraBehaviours"), ExtraBehaviours);
	}
	return O;
}

bool UBRSpawnSubsystem::RunCommand(const FString& Cmd, const TArray<FString>& Args, FOutputDevice& Ar)
{
	auto Say = [&Ar](const FString& S)
	{
		Ar.Log(S);
		if (GEngine)
		{
			GEngine->AddOnScreenDebugMessage(-1, 4.f, FColor(255, 220, 120), S);
		}
	};
	BRData::EnsureLoaded();
	if (Cmd == TEXT("spawn"))
	{
		if (Args.Num() < 1)
		{
			Say(TEXT("usage: br.Spawn <id> [key=value ...]   (br.List for ids)"));
			return true;
		}
		const FName Id(*Args[0]);
		TMap<FString, FString> R;
		TSharedPtr<FJsonObject> Ov = ParseOverrides(Args, 1, R);
		const TArray<TSharedPtr<FJsonValue>>* Extra = nullptr;
		if (Ov->TryGetArrayField(TEXT("_extraBehaviours"), Extra))
		{
			// behaviour=x appends to the spec's own list
			TArray<TSharedPtr<FJsonValue>> All;
			if (const FBRSpawnDef* D = BRData::FindSpawnable(Id))
			{
				const TArray<TSharedPtr<FJsonValue>>* Own = nullptr;
				if (D->Json->TryGetArrayField(TEXT("behaviours"), Own))
				{
					All = *Own;
				}
			}
			All.Append(*Extra);
			Ov->RemoveField(TEXT("_extraBehaviours"));
			Ov->SetArrayField(TEXT("behaviours"), All);
		}
		const int32 Count = FMath::Clamp(R.Contains(TEXT("count")) ? FCString::Atoi(*R[TEXT("count")]) : 1, 1, 200);
		const float Spacing = R.Contains(TEXT("spacing")) ? FCString::Atof(*R[TEXT("spacing")]) : 1.0f;
		const bool bSnap = !R.Contains(TEXT("snap")) || R[TEXT("snap")] != TEXT("0");
		for (int32 I = 0; I < Count; ++I)
		{
			FString Info;
			const float Side = (I - (Count - 1) * 0.5f) * Spacing;
			if (const FString* At = R.Find(TEXT("at")))
			{
				TArray<FString> P;
				At->ParseIntoArray(P, TEXT(","));
				const FVector Pos = P.Num() >= 3 ? FVector(FCString::Atod(*P[0]), FCString::Atod(*P[1]), FCString::Atod(*P[2])) : FVector::ZeroVector;
				const float Yaw = R.Contains(TEXT("yaw")) ? FCString::Atof(*R[TEXT("yaw")]) : 0.f;
				Spawn(Id, FTransform(FRotator(0, Yaw, 0), Pos + FVector(0, Side * 100.0, 0)), Ov, bSnap, false, &Info);
			}
			else
			{
				const float Dist = R.Contains(TEXT("dist")) ? FCString::Atof(*R[TEXT("dist")]) : 6.f;
				SpawnInView(Id, Dist, Ov, Side, &Info);
			}
			Say(Info);
		}
		return true;
	}
	if (Cmd == TEXT("despawn"))
	{
		Say(FString::Printf(TEXT("despawned %d"), Despawn(Args.Num() > 0 ? Args[0] : TEXT("last"))));
		return true;
	}
	if (Cmd == TEXT("respawn"))
	{
		ResetAll();
		Say(FString::Printf(TEXT("respawned %d objects"), Records.Num()));
		return true;
	}
	if (Cmd == TEXT("reload"))
	{
		BRData::Reload();
		ApplyAttachRules();
		if (Args.Num() > 0 && Args[0].Equals(TEXT("respawn"), ESearchCase::IgnoreCase))
		{
			SpawnLayout();
			ResetAll();
		}
		Say(FString::Printf(TEXT("BRData v%d: %d materials, %d spawnables, %d placements"), BRData::Version(), BRData::MaterialIds().Num(),
		                    BRData::SpawnableIds().Num(), BRData::Layout().Num()));
		return true;
	}
	if (Cmd == TEXT("list"))
	{
		TArray<FString> S, M;
		for (const FName N : BRData::SpawnableIds()) S.Add(N.ToString());
		for (const FName N : BRData::MaterialIds()) M.Add(N.ToString());
		M.Sort();
		Ar.Log(FString::Printf(TEXT("spawnables: %s"), *FString::Join(S, TEXT(", "))));
		Ar.Log(FString::Printf(TEXT("materials: %s"), *FString::Join(M, TEXT(", "))));
		Ar.Log(FString::Printf(TEXT("behaviours: %s"), *FString::Join(BRBehaviours::Types(), TEXT(", "))));
		Ar.Log(FString::Printf(TEXT("generators: %s"), *FString::Join(BRGenerators::Names(), TEXT(", "))));
		Ar.Log(FString::Printf(TEXT("spawned now: %d"), Records.Num()));
		return true;
	}
	return false;
}
