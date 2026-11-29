// W9 MHCLOTH: clothing / body-skin material overrides at spawn. See BRHumanCloth.h.
#include "Human/BRHumanCloth.h"

#include "CollisionQueryParams.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Human/BRHumanTarget.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectIterator.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRCloth, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarBRClothForce(TEXT("br.cloth.Force"), -1,
		TEXT("W9 MHCLOTH: -1 = Config/BRData/Human/clothing.json decides (\"enabled\"), 0 = shipped clothing, 1 = photoreal clothing. ")
		TEXT("Applies to humans spawned afterwards (key H / br.Respawn)."));
	TAutoConsoleVariable<int32> CVarBRClothCPD(TEXT("br.cloth.CPD"), 1,
		TEXT("W9 MHCLOTH: 1 = write the per-human variation (Custom Primitive Data), 0 = leave it unset (garment defaults; debugging)."));
	TAutoConsoleVariable<int32> CVarBRClothSkinForce(TEXT("br.cloth.SkinForce"), -1,
		TEXT("W9 MHCLOTH: -1 = clothing.json skin.enabled decides, 0 = shipped body skin, 1 = MHCLOTH body skin (hands / arms / neck)."));

	TSharedPtr<FJsonObject> BRClothJson()
	{
		return BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("clothing.json"));
	}

	bool BRClothSwitch(const TSharedPtr<FJsonObject>& J, const TCHAR* Path, int32 Force)
	{
		if (Force >= 0)
		{
			return Force > 0;
		}
		return J.IsValid() && BRData::Bool(J, Path, false);
	}

	/** Slot name -> MI path for Variant from one table ("variants" of the clothing root or of the "skin" section). */
	void BRClothCollect(const TSharedPtr<FJsonObject>& Table, FName Variant, TMap<FName, FString>& Out, const TCHAR* Key = TEXT("slots"))
	{
		TSharedPtr<FJsonObject> V = BRData::Obj(Table, FString::Printf(TEXT("variants.%s.%s"), *Variant.ToString(), Key));
		if (!V.IsValid() && FCString::Strcmp(Key, TEXT("slots")) != 0)
		{
			V = BRData::Obj(Table, FString::Printf(TEXT("variants.%s.slots"), *Variant.ToString()));
		}
		if (!V.IsValid())
		{
			return;
		}
		for (const auto& KV : V->Values)
		{
			const FString Key(*KV.Key);
			FString Path;
			if (!Key.StartsWith(TEXT("_")) && KV.Value.IsValid() && KV.Value->TryGetString(Path) && !Path.IsEmpty())
			{
				Out.Add(FName(*Key), Path);
			}
		}
	}

	float BRClothRange(const TSharedPtr<FJsonObject>& J, const FString& Path, float Default, FRandomStream& R, float Jitter)
	{
		const float Base = static_cast<float>(BRData::Num(J, Path, Default));
		return FMath::Clamp(Base + R.FRandRange(-Jitter, Jitter), 0.f, 1.f);
	}
}

bool BRHumanCloth::IsEnabled()
{
	return BRClothSwitch(BRClothJson(), TEXT("enabled"), CVarBRClothForce.GetValueOnGameThread());
}

int32 BRHumanCloth::ApplyToComponent(const AActor* Owner, FName Variant, USkeletalMeshComponent* C)
{
	USkeletalMesh* Mesh = C ? C->GetSkeletalMeshAsset() : nullptr;
	if (!Mesh || Variant.IsNone())
	{
		return 0;
	}
	const TSharedPtr<FJsonObject> J = BRClothJson();
	const bool bCloth = BRClothSwitch(J, TEXT("enabled"), CVarBRClothForce.GetValueOnGameThread());
	const bool bSkin = BRClothSwitch(J, TEXT("skin.enabled"), CVarBRClothSkinForce.GetValueOnGameThread());
	if (!J.IsValid() || (!bCloth && !bSkin))
	{
		return 0;
	}
	TMap<FName, FString> Map;
	if (bCloth)
	{
		BRClothCollect(J, Variant, Map);
	}
	if (bSkin)
	{
		// the face / neck belong to the MetaHuman head (W9 MHGEN): sections listed in skin.excludeSections keep their skin
		bool bExcluded = false;
		const TArray<TSharedPtr<FJsonValue>>* Ex = nullptr;
		const TSharedPtr<FJsonObject> SkinJ = BRData::Obj(J, TEXT("skin"));
		if (SkinJ.IsValid() && SkinJ->TryGetArrayField(TEXT("excludeSections"), Ex))
		{
			for (const TSharedPtr<FJsonValue>& E : *Ex)
			{
				bExcluded |= E.IsValid() && C->GetFName() == FName(*E->AsString());
			}
		}
		if (!bExcluded)
		{
			// W9 MHGEN: with the MetaHuman face on (mh_faces.json enabled + an entry for this variant / useTestForAll) the body skin
			// is tinted toward the face (bodyTintLinear baked into MI_BRHC_<v>_skin_mh = skin.variants.<v>.slotsMH)
			const TSharedPtr<FJsonObject> Mh = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_faces.json"));
			const bool bMH = Mh.IsValid() && BRData::Bool(Mh, TEXT("enabled"), false) &&
				(BRData::Obj(Mh, FString::Printf(TEXT("variants.%s"), *Variant.ToString())).IsValid() ||
				 (BRData::Bool(Mh, TEXT("useTestForAll"), false) && BRData::Obj(Mh, TEXT("variants._test")).IsValid()));
			BRClothCollect(SkinJ, Variant, Map, bMH ? TEXT("slotsMH") : TEXT("slots"));
		}
	}
	if (Map.Num() == 0)
	{
		return 0;
	}
	int32 N = 0;
	const TArray<FSkeletalMaterial>& Mats = Mesh->GetMaterials();
	for (int32 I = 0; I < Mats.Num(); ++I)
	{
		const FString* Path = Map.Find(Mats[I].MaterialSlotName);
		if (!Path)
		{
			continue;
		}
		UMaterialInterface* Mi = LoadObject<UMaterialInterface>(nullptr, **Path);
		if (!Mi)
		{
			UE_LOG(LogBRCloth, Warning, TEXT("BRCLOTH %s %s slot %s: material '%s' not found (slot keeps the shipped material)"), *GetNameSafe(Owner),
			       *Variant.ToString(), *Mats[I].MaterialSlotName.ToString(), **Path);
			continue;
		}
		C->SetMaterial(I, Mi);
		++N;
	}
	if (N > 0 && CVarBRClothCPD.GetValueOnGameThread() != 0)
	{
		// per-human variation, read by the M_BRHC_* masters through Custom Primitive Data (one seed per actor: every section of
		// one person matches, two people of the same variant differ)
		const int32 Base = static_cast<int32>(BRData::Num(J, TEXT("cpdBase"), 8.0));
		const FString VPath = FString::Printf(TEXT("variants.%s."), *Variant.ToString());
		FRandomStream R(static_cast<int32>(GetTypeHash(Owner ? Owner->GetFName() : FName(NAME_None)) ^ 0x6C1A7E55u));
		const float Jw = static_cast<float>(BRData::Num(J, TEXT("variation.wearJitter"), 0.2));
		const float Jd = static_cast<float>(BRData::Num(J, TEXT("variation.dirtJitter"), 0.2));
		const float Jl = static_cast<float>(BRData::Num(J, TEXT("variation.lintJitter"), 0.25));
		const float Seed = 0.001f + 0.998f * R.FRand();   // never 0: 0 = "not set" (severed pieces) in the material
		const float Wear = BRClothRange(J, VPath + TEXT("wear"), static_cast<float>(BRData::Num(J, TEXT("variation.wear"), 0.35)), R, Jw);
		const float Dirt = BRClothRange(J, VPath + TEXT("dirt"), static_cast<float>(BRData::Num(J, TEXT("variation.dirt"), 0.25)), R, Jd);
		const float Lint = BRClothRange(J, VPath + TEXT("lint"), static_cast<float>(BRData::Num(J, TEXT("variation.lint"), 0.4)), R, Jl);
		C->SetCustomPrimitiveDataFloat(Base + 0, Seed);
		C->SetCustomPrimitiveDataFloat(Base + 1, Wear);
		C->SetCustomPrimitiveDataFloat(Base + 2, Dirt);
		C->SetCustomPrimitiveDataFloat(Base + 3, Lint);
		UE_LOG(LogBRCloth, Verbose, TEXT("BRCLOTH %s %s %s: %d slots, seed %.3f wear %.2f dirt %.2f lint %.2f"), *GetNameSafe(Owner), *Variant.ToString(),
		       *C->GetName(), N, Seed, Wear, Dirt, Lint);
	}
	return N;
}

namespace
{
	FAutoConsoleCommandWithWorldAndArgs GBRClothInfo(TEXT("br.cloth.Info"), TEXT("br.cloth.Info: clothing overrides on the spawned humans"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH info: table %s (br.cloth.Force %d)"), BRHumanCloth::IsEnabled() ? TEXT("ON") : TEXT("off"),
			       CVarBRClothForce.GetValueOnGameThread());
			TMap<FString, int32> PerActor;
			for (TObjectIterator<USkeletalMeshComponent> It; It; ++It)
			{
				USkeletalMeshComponent* C = *It;
				AActor* A = C ? C->GetOwner() : nullptr;
				if (!A || A->GetWorld() != W || !A->GetClass()->GetName().Contains(TEXT("BRHumanTarget")))
				{
					continue;
				}
				for (int32 I = 0; I < C->GetNumMaterials(); ++I)
				{
					UMaterialInterface* M = C->GetMaterial(I);
					const UMaterialInterface* Root = M;
					// MIDs made by BLOOD / SLICE: report their parent
					while (const UMaterialInstance* Mi = Cast<UMaterialInstance>(Root))
					{
						if (Root->GetName().StartsWith(TEXT("MI_")))
						{
							break;
						}
						Root = Mi->Parent;
					}
					if (Root && Root->GetName().Contains(TEXT("BRHC")))
					{
						PerActor.FindOrAdd(A->GetName())++;
					}
				}
			}
			for (const TPair<FString, int32>& KV : PerActor)
			{
				UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH   %s: %d slots on MHCLOTH materials"), *KV.Key, KV.Value);
			}
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH info: %d humans with MHCLOTH materials"), PerActor.Num());
		}));
	// br.cloth.Cam <i|nearest|at:x,y> [dist=100] [az=0] [h=120] [lookh=<h>] [fov=35]: camera framing a human's clothes (body-relative:
	// az 0 = in front of the body, h / lookh = eye / aim height in cm above the feet); i = index in actor-name order

	FString BRClothArg(const TArray<FString>& A, const TCHAR* Key, const TCHAR* Def)
	{
		const FString K = FString(Key) + TEXT("=");
		for (const FString& S : A)
		{
			if (S.StartsWith(K))
			{
				return S.RightChop(K.Len());
			}
		}
		return Def;
	}

	// last br.cloth.FireAt entry point per human, in the hit bone's space (follows the body when it falls)
	struct FBRClothHit
	{
		FName Bone;
		FVector LocalP = FVector::ZeroVector, LocalDir = FVector::ForwardVector;
	};
	TMap<TWeakObjectPtr<AActor>, FBRClothHit> GBRClothHits;

	ABRHumanTarget* BRClothPick(UWorld* W, const FString& Sel)
	{
		TArray<ABRHumanTarget*> Hs;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			Hs.Add(*It);
		}
		Hs.Sort([](const ABRHumanTarget& L, const ABRHumanTarget& R) { return L.GetName() < R.GetName(); });
		if (Sel.StartsWith(TEXT("at:")))
		{
			FString Xs, Ys;
			Sel.RightChop(3).Split(TEXT(","), &Xs, &Ys);
			const FVector2D P(FCString::Atof(*Xs), FCString::Atof(*Ys));
			ABRHumanTarget* H = nullptr;
			double Best = 1e30;
			for (ABRHumanTarget* C : Hs)
			{
				const double D = FVector2D::DistSquared(FVector2D(C->GetActorLocation()), P);
				if (D < Best)
				{
					Best = D;
					H = C;
				}
			}
			return H;
		}
		return Hs.IsValidIndex(FCString::Atoi(*Sel)) ? Hs[FCString::Atoi(*Sel)] : nullptr;
	}

	// br.cloth.FireAt <i|at:x,y> <bone> [gun=p17] [dist=400] [az=0] [dz=0]: a real bullet (br.Fire) from in front of the body at the
	// bone's current world position (+dz cm), e.g. a 9 mm chest shot: br.cloth.FireAt at:1300,300 spine_04 gun=p17
	FAutoConsoleCommandWithWorldAndArgs GBRClothFire(TEXT("br.cloth.FireAt"),
		TEXT("br.cloth.FireAt <i|at:x,y> <bone> [gun=p17] [dist=400] [az=0] [dz=0]: real bullet at a human's bone from the front"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
			ABRHumanTarget* H = Args.Num() > 1 ? BRClothPick(W, Args[0]) : nullptr;
			USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
			if (!B || !GEngine || B->GetBoneIndex(FName(*Args[1])) == INDEX_NONE)
			{
				UE_LOG(LogBRCloth, Warning, TEXT("BRCLOTH FireAt: no human / bone"));
				return;
			}
			const FVector T = B->GetBoneLocation(FName(*Args[1])) + FVector(0, 0, FCString::Atof(*BRClothArg(Args, TEXT("dz"), TEXT("0"))));
			const FVector Fwd = B->GetComponentRotation().RotateVector(FVector(0, 1, 0)).GetSafeNormal2D()
				.RotateAngleAxis(-FCString::Atof(*BRClothArg(Args, TEXT("az"), TEXT("0"))), FVector::UpVector);
			const FVector F = T + Fwd * FCString::Atof(*BRClothArg(Args, TEXT("dist"), TEXT("400")));
			const FVector To = T - Fwd * 40.f;
			// remember the entry point (trace against the body's physics asset) in the bone's space for br.cloth.Cam wound=1
			FHitResult Hr;
			FVector Entry = T + Fwd * 12.f;
			if (W->LineTraceSingleByChannel(Hr, F, To, ECC_Visibility) && Hr.GetActor() == H)
			{
				Entry = Hr.ImpactPoint;
			}
			const FTransform BoneTm = B->GetBoneTransform(B->GetBoneIndex(FName(*Args[1])));
			FBRClothHit& Rec = GBRClothHits.FindOrAdd(H);
			Rec.Bone = FName(*Args[1]);
			Rec.LocalP = BoneTm.InverseTransformPosition(Entry);
			Rec.LocalDir = BoneTm.InverseTransformVectorNoScale(Fwd);
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH FireAt %s %s at %s (entry %s)"), *H->GetName(), *Args[1], *T.ToCompactString(), *Entry.ToCompactString());
			GEngine->Exec(W, *FString::Printf(TEXT("br.Fire %s %.1f %.1f %.1f %.1f %.1f %.1f"), *BRClothArg(Args, TEXT("gun"), TEXT("p17")), F.X, F.Y, F.Z, To.X, To.Y, To.Z));
		}));

	FAutoConsoleCommandWithWorldAndArgs GBRClothCam(TEXT("br.cloth.Cam"),
		TEXT("br.cloth.Cam <i|at:x,y> [dist=100] [az=0] [h=120] [lookh=h] [fov=35] [bone=<name> dz=0 dh=0]: camera on a human's clothes"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
			TArray<ABRHumanTarget*> Hs;
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
			{
				Hs.Add(*It);
			}
			Hs.Sort([](const ABRHumanTarget& L, const ABRHumanTarget& R) { return L.GetName() < R.GetName(); });
			const FString Sel = Args.Num() > 0 ? Args[0] : FString(TEXT("0"));
			ABRHumanTarget* H = nullptr;
			if (Sel.StartsWith(TEXT("at:")))
			{
				FString Xs, Ys;
				Sel.RightChop(3).Split(TEXT(","), &Xs, &Ys);
				const FVector2D P(FCString::Atof(*Xs), FCString::Atof(*Ys));
				double Best = 1e30;
				for (ABRHumanTarget* C : Hs)
				{
					const double D = FVector2D::DistSquared(FVector2D(C->GetActorLocation()), P);
					if (D < Best)
					{
						Best = D;
						H = C;
					}
				}
			}
			else if (Hs.IsValidIndex(FCString::Atoi(*Sel)))
			{
				H = Hs[FCString::Atoi(*Sel)];
			}
			USkeletalMeshComponent* B = H ? H->GetBody() : nullptr;
			if (!B || !GEngine)
			{
				UE_LOG(LogBRCloth, Warning, TEXT("BRCLOTH Cam: no human '%s' (%d humans)"), *Sel, Hs.Num());
				return;
			}
			const float Dist = FCString::Atof(*BRClothArg(Args, TEXT("dist"), TEXT("100")));
			const float Az = FCString::Atof(*BRClothArg(Args, TEXT("az"), TEXT("0")));
			const float Hh = FCString::Atof(*BRClothArg(Args, TEXT("h"), TEXT("120")));
			const float Lh = FCString::Atof(*BRClothArg(Args, TEXT("lookh"), *FString::SanitizeFloat(Hh)));
			const float Fov = FCString::Atof(*BRClothArg(Args, TEXT("fov"), TEXT("35")));
			const FVector Fwd = B->GetComponentRotation().RotateVector(FVector(0, 1, 0)).GetSafeNormal2D();   // the meshes face +Y
			const FVector Pel = B->GetBoneLocation(TEXT("pelvis"));
			const double Feet = B->Bounds.GetBox().Min.Z;
			FVector Look(Pel.X, Pel.Y, Feet + Lh);
			const FVector Dir = Fwd.RotateAngleAxis(-Az, FVector::UpVector);
			FVector Eye = Look + Dir * Dist;
			Eye.Z = Feet + Hh;
			const FBRClothHit* Hit = GBRClothHits.Find(H);
			if (BRClothArg(Args, TEXT("wound"), TEXT("0")) != TEXT("0") && Hit && B->GetBoneIndex(Hit->Bone) != INDEX_NONE)
			{
				// frame the last FireAt entry wound, from the side the bullet came from (in the bone's frame: valid after a fall)
				const FTransform Tm = B->GetBoneTransform(B->GetBoneIndex(Hit->Bone));
				Look = Tm.TransformPosition(Hit->LocalP);
				Eye = Look + Tm.TransformVectorNoScale(Hit->LocalDir).GetSafeNormal() * Dist
					+ FVector(0, 0, FCString::Atof(*BRClothArg(Args, TEXT("dh"), TEXT("0"))));
			}
			const FString BoneS = (BRClothArg(Args, TEXT("wound"), TEXT("0")) != TEXT("0") && Hit) ? FString() : BRClothArg(Args, TEXT("bone"), TEXT(""));
			if (!BoneS.IsEmpty() && B->GetBoneIndex(FName(*BoneS)) != INDEX_NONE)
			{
				// follow a bone (a staggering / collapsing body): look at the bone (+dz), eye dist in front (+dh above)
				Look = B->GetBoneLocation(FName(*BoneS)) + FVector(0, 0, FCString::Atof(*BRClothArg(Args, TEXT("dz"), TEXT("0"))));
				Eye = Look + Dir * Dist + FVector(0, 0, FCString::Atof(*BRClothArg(Args, TEXT("dh"), TEXT("0"))));
			}
			const FRotator R = (Look - Eye).Rotation();
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH Cam %s (%s): eye %s"), *H->GetName(), *H->GetVariant().ToString(), *Eye.ToCompactString());
			GEngine->Exec(W, *FString::Printf(TEXT("br.human.Cam %.2f %.2f %.2f %.3f %.3f %.2f"), Eye.X, Eye.Y, Eye.Z, R.Pitch, R.Yaw, Fov));
		}));
	// br.cloth.Param <name> <value> | <name> <r> <g> <b> <a>: sets a scalar / vector parameter on every MHCLOTH material instance
	// (the MIDs BLOOD / SLICE made from them) of the spawned humans: live look tuning and the master's DebugView
	FAutoConsoleCommandWithWorldAndArgs GBRClothParam(TEXT("br.cloth.Param"),
		TEXT("br.cloth.Param <name> <value> | <name> <r> <g> <b> <a>: set a parameter on all MHCLOTH materials of the spawned humans"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
			if (Args.Num() < 2)
			{
				return;
			}
			const FName Name(*Args[0]);
			int32 N = 0;
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
			{
				TArray<USkeletalMeshComponent*> Cs;
				It->GetComponents<USkeletalMeshComponent>(Cs);
				for (USkeletalMeshComponent* C : Cs)
				{
					for (int32 I = 0; I < C->GetNumMaterials(); ++I)
					{
						UMaterialInstanceDynamic* M = Cast<UMaterialInstanceDynamic>(C->GetMaterial(I));
						const UMaterial* Base = M ? M->GetMaterial() : nullptr;
						if (!Base || !Base->GetName().Contains(TEXT("BRHC")))
						{
							continue;
						}
						if (Args.Num() >= 5)
						{
							M->SetVectorParameterValue(Name, FLinearColor(FCString::Atof(*Args[1]), FCString::Atof(*Args[2]), FCString::Atof(*Args[3]), FCString::Atof(*Args[4])));
						}
						else
						{
							M->SetScalarParameterValue(Name, FCString::Atof(*Args[1]));
						}
						++N;
					}
				}
			}
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH Param %s -> %d material instances"), *Name.ToString(), N);
		}));
	// br.cloth.Exec <at:x,y> <console command with {i}>: {i} = the SLICE index (UBRSliceComponent::GetAll order: actor-iterator order of
	// the humans that have a BRSliceComponent) of the human nearest to x,y; {name} = its actor name. Tests only.
	FAutoConsoleCommandWithWorldAndArgs GBRClothExec(TEXT("br.cloth.Exec"),
		TEXT("br.cloth.Exec <at:x,y> <command with {i} = slice index / {name}>"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) {
			if (Args.Num() < 2 || !GEngine || !Args[0].StartsWith(TEXT("at:")))
			{
				return;
			}
			FString Xs, Ys;
			Args[0].RightChop(3).Split(TEXT(","), &Xs, &Ys);
			const FVector2D P(FCString::Atof(*Xs), FCString::Atof(*Ys));
			UClass* SliceCls = FindFirstObject<UClass>(TEXT("BRSliceComponent"), EFindFirstObjectOptions::NativeFirst);
			int32 Idx = 0, BestIdx = -1;
			double Best = 1e30;
			FString BestName;
			for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
			{
				if (SliceCls && !It->FindComponentByClass(SliceCls))
				{
					continue;
				}
				const double D = FVector2D::DistSquared(FVector2D(It->GetActorLocation()), P);
				if (D < Best)
				{
					Best = D;
					BestIdx = Idx;
					BestName = It->GetName();
				}
				++Idx;
			}
			FString Cmd = FString::Join(TArrayView<const FString>(Args).RightChop(1), TEXT(" "));
			Cmd.ReplaceInline(TEXT("{i}"), *FString::FromInt(BestIdx));
			Cmd.ReplaceInline(TEXT("{name}"), *BestName);
			UE_LOG(LogBRCloth, Log, TEXT("BRCLOTH Exec (%s = %d): %s"), *BestName, BestIdx, *Cmd);
			GEngine->Exec(W, *Cmd);
		}));
}
