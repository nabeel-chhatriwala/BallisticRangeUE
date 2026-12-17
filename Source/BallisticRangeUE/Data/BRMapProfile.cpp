// BRMapProfile.cpp — W14 CORE: see BRMapProfile.h.
#include "Data/BRMapProfile.h"

#include "Components/CapsuleComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/LevelStreamingAlwaysLoaded.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialParameterCollection.h"
#include "Materials/MaterialParameterCollectionInstance.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY(LogBRMap);

static TAutoConsoleVariable<int32> CVarBRMapProfiles(TEXT("br.map.Profiles"), 1,
	TEXT("W14 CORE rollback: 1 = read Config/BRData/Maps/<map>.json profiles (default); 0 = ignore them: every map behaves as Range_Main did before W14 ")
	TEXT("(range targets, layout, humans, the water.json lake, the old 'every streaming level loaded' readiness gates). Also -BRMapProfiles=0."));

namespace BRMapLocal
{
// Maps using the building kit load this collection through their materials. Leave other worlds alone.
UMaterialParameterCollectionInstance* KitLighting(UWorld* World)
{
	auto* Collection = FindObject<UMaterialParameterCollection>(nullptr, TEXT("/Game/BRMaps/Materials/MPC_Kit.MPC_Kit"));
	return World && Collection ? World->GetParameterCollectionInstance(Collection) : nullptr;
}

bool ProfilesOn()
{
	static int32 Cmd = -2;
	if (Cmd == -2)
	{
		Cmd = -1;
		int32 V = 1;
		if (FParse::Value(FCommandLine::Get(), TEXT("BRMapProfiles="), V)) { Cmd = V != 0 ? 1 : 0; }
	}
	return Cmd >= 0 ? Cmd == 1 : CVarBRMapProfiles.GetValueOnGameThread() != 0;
}

struct FEntry
{
	FBRMapProfile P;
	FDateTime Stamp;
	bool bExists = false;
	bool bParsed = false;
	double CheckedAt = -1.0e9;
};
TMap<FString, TSharedPtr<FEntry>>& Cache()
{
	static TMap<FString, TSharedPtr<FEntry>> C;
	return C;
}

FString Dir() { return BRData::Root() / TEXT("Maps"); }

void Strings(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, TArray<FString>& Out, bool& bHas)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (O.IsValid() && O->TryGetArrayField(Key, A) && A)
	{
		bHas = true;
		Out.Reset();
		for (const TSharedPtr<FJsonValue>& V : *A)
		{
			FString S;
			if (V.IsValid() && V->TryGetString(S) && !S.IsEmpty()) { Out.Add(S); }
		}
	}
}

bool Num2(const TSharedPtr<FJsonValue>& V, double& A, double& B)
{
	const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
	if (!V.IsValid() || !V->TryGetArray(Arr) || !Arr || Arr->Num() < 2) { return false; }
	A = (*Arr)[0]->AsNumber();
	B = (*Arr)[1]->AsNumber();
	return true;
}

FVector Vec3(const TSharedPtr<FJsonValue>& V)
{
	const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
	FVector R = FVector::ZeroVector;
	if (V.IsValid() && V->TryGetArray(Arr) && Arr)
	{
		for (int32 I = 0; I < 3 && I < Arr->Num(); ++I) { R[I] = (*Arr)[I]->AsNumber(); }
	}
	return R;
}

void Parse(const TSharedPtr<FJsonObject>& J, FBRMapProfile& P)
{
	P.Json = J;
	P.bFromFile = true;
	FString S;
	if (J->TryGetStringField(TEXT("map"), S) && !S.IsEmpty())
	{
		int32 Dot = INDEX_NONE;
		P.MapPath = S.FindChar(TEXT('.'), Dot) ? S.Left(Dot) : S;   // "/Game/X/Y.Y" -> "/Game/X/Y"
	}
	J->TryGetStringField(TEXT("title"), P.Title);
	J->TryGetBoolField(TEXT("menuMap"), P.bMenuMap);
	if (!J->HasField(TEXT("menuMap"))) { P.bMenuMap = false; }   // a profile file without menuMap is a campaign / extra map
	J->TryGetBoolField(TEXT("freeRange"), P.bFreeRange);
	if (!J->HasField(TEXT("freeRange"))) { P.bFreeRange = P.bMenuMap; }
	const TSharedPtr<FJsonObject>* Posts = nullptr;
	if (J->TryGetObjectField(TEXT("posts"), Posts) && Posts && Posts->IsValid())
	{
		for (const auto& KV : (*Posts)->Values) { P.PostsM.Add(FString(*KV.Key), Vec3(KV.Value)); }
	}
	double Up = P.GroundUpM, Down = P.GroundDownM;
	if (Num2(J->TryGetField(TEXT("groundWindowM")), Up, Down))
	{
		P.GroundUpM = static_cast<float>(FMath::Max(1.0, Up));
		P.GroundDownM = static_cast<float>(FMath::Max(1.0, Down));
	}
	if (const TSharedPtr<FJsonValue> T = J->TryGetField(TEXT("targets")))
	{
		const TSharedPtr<FJsonObject>* To = nullptr;
		if (T->IsNull()) { P.Targets = FBRMapProfile::ETargets::None; }
		else if (T->TryGetObject(To) && To && To->IsValid())
		{
			P.Targets = FBRMapProfile::ETargets::Inline;
			for (const auto& KV : (*To)->Values) { P.InlineTargetsM.Add(TPair<FString, FVector>(FString(*KV.Key), Vec3(KV.Value))); }
		}
		else if (T->TryGetString(S))
		{
			P.Targets = S.Equals(TEXT("none"), ESearchCase::IgnoreCase) ? FBRMapProfile::ETargets::None : FBRMapProfile::ETargets::Range;
			if (!S.Equals(TEXT("none"), ESearchCase::IgnoreCase) && !S.Equals(TEXT("range"), ESearchCase::IgnoreCase))
			{
				UE_LOG(LogBRMap, Error, TEXT("BRMAP profile %s: targets '%s' is not \"range\", \"none\" or an object (using range)"), *P.ShortName, *S);
			}
		}
	}
	if (const TSharedPtr<FJsonValue> L = J->TryGetField(TEXT("layout")))
	{
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (L->IsNull()) { P.bLayoutAll = false; }
		else if (L->TryGetString(S)) { P.bLayoutAll = S.Equals(TEXT("all"), ESearchCase::IgnoreCase); }
		else if (L->TryGetArray(A) && A)
		{
			P.bLayoutAll = false;
			for (const TSharedPtr<FJsonValue>& V : *A) { FString F; if (V.IsValid() && V->TryGetString(F)) { P.LayoutFiles.Add(F); } }
		}
	}
	if (const TSharedPtr<FJsonValue> H = J->TryGetField(TEXT("freeHumans")))
	{
		P.FreeHumans = H->IsNull() ? FString() : H->AsString();
	}
	if (const TSharedPtr<FJsonValue> Lk = J->TryGetField(TEXT("lake")))
	{
		const TSharedPtr<FJsonObject>* Lo = nullptr;
		if (Lk->IsNull()) { P.bLakeLegacy = false; P.bLake = false; }
		else if (Lk->TryGetObject(Lo) && Lo && Lo->IsValid())
		{
			const TArray<TSharedPtr<FJsonValue>>* Box = nullptr;
			if ((*Lo)->TryGetArrayField(TEXT("box"), Box) && Box && Box->Num() == 4)
			{
				P.bLakeLegacy = false;
				P.bLake = true;
				P.LakeX0 = (*Box)[0]->AsNumber(); P.LakeX1 = (*Box)[1]->AsNumber(); P.LakeY0 = (*Box)[2]->AsNumber(); P.LakeY1 = (*Box)[3]->AsNumber();
				double Lv = 0.0;
				(*Lo)->TryGetNumberField(TEXT("level"), Lv);
				P.LakeLevelM = static_cast<float>(Lv);
				double Px = 0.0, Py = 0.0;
				if (Num2((*Lo)->TryGetField(TEXT("probe")), Px, Py)) { P.bLakeProbe = true; P.LakeProbeM = FVector2D(Px, Py); }
			}
			else
			{
				UE_LOG(LogBRMap, Error, TEXT("BRMAP profile %s: lake needs \"box\": [x0, x1, y0, y1] (metres) - no lake"), *P.ShortName);
				P.bLakeLegacy = false;
				P.bLake = false;
			}
		}
		// any string ("water.json"): the legacy water.json lake
	}
	const TSharedPtr<FJsonObject>* Te = nullptr;
	if (J->TryGetObjectField(TEXT("terrain"), Te) && Te && Te->IsValid())
	{
		(*Te)->TryGetBoolField(TEXT("dig"), P.bDig);
		double X = 0.0, Y = 0.0;
		if (Num2((*Te)->TryGetField(TEXT("farCenterM")), X, Y)) { P.bFarCenter = true; P.FarCenterM = FVector2D(X, Y); }
		(*Te)->TryGetStringField(TEXT("patchMaterial"), P.PatchMaterial);
	}
	const TSharedPtr<FJsonObject>* Lv = nullptr;
	if (J->TryGetObjectField(TEXT("levels"), Lv) && Lv && Lv->IsValid())
	{
		Strings(*Lv, TEXT("prepare"), P.PrepLevels, P.bHasPrep);
		Strings(*Lv, TEXT("clutter"), P.ClutterLevels, P.bHasClutter);
		Strings(*Lv, TEXT("veg"), P.VegLevels, P.bHasVeg);
		Strings(*Lv, TEXT("labDrop"), P.LabDropLevels, P.bHasLabDrop);
		if (!P.bHasVeg && P.bHasPrep)
		{
			// default: the prepare levels named *_Veg are the vegetation levels (finer collision threshold)
			P.bHasVeg = true;
			for (const FString& N : P.PrepLevels) { if (N.EndsWith(TEXT("_Veg"))) { P.VegLevels.Add(N); } }
		}
	}
	const TSharedPtr<FJsonObject>* Li = nullptr;
	if (J->TryGetObjectField(TEXT("lighting"), Li) && Li && Li->IsValid())
	{
		(*Li)->TryGetStringField(TEXT("default"), P.DefaultLight);
		bool bDummy = false;
		Strings(*Li, TEXT("presets"), P.LightPresets, bDummy);
		if (!P.DefaultLight.IsEmpty()) { P.LightPresets.AddUnique(P.DefaultLight); }
	}
	bool bDummy = false;
	Strings(J, TEXT("dress"), P.Dress, bDummy);
	const TSharedPtr<FJsonObject>* Fb = nullptr;
	if (J->TryGetObjectField(TEXT("flyby"), Fb) && Fb && Fb->IsValid()) { P.Flyby = *Fb; }
	J->TryGetBoolField(TEXT("timeOfDay"), P.bTimeOfDay);
}

FString Summary(const FBRMapProfile& P)
{
	FString Posts;
	for (const auto& KV : P.PostsM) { Posts += FString::Printf(TEXT("%s%s"), Posts.IsEmpty() ? TEXT("") : TEXT(","), *KV.Key); }
	return FString::Printf(TEXT("%s menuMap=%d freeRange=%d targets=%s layout=%s freeHumans='%s' lake=%s dig=%d light=%s(%d) dress=%d tod=%d posts=[%s]"),
	                       P.bFromFile ? TEXT("file") : TEXT("defaults (no file)"), P.bMenuMap, P.bFreeRange,
	                       P.Targets == FBRMapProfile::ETargets::Range ? TEXT("range") : P.Targets == FBRMapProfile::ETargets::None ? TEXT("none") : TEXT("inline"),
	                       P.bLayoutAll ? TEXT("all") : *FString::Printf(TEXT("%d files"), P.LayoutFiles.Num()), *P.FreeHumans,
	                       P.bLakeLegacy ? TEXT("water.json") : P.bLake ? TEXT("profile") : TEXT("none"), P.bDig ? 1 : 0, *P.DefaultLight, P.LightPresets.Num(),
	                       P.Dress.Num(), P.bTimeOfDay ? 1 : 0, *Posts);
}

FEntry& Lookup(const FString& Short)
{
	TSharedPtr<FEntry>& Ptr = Cache().FindOrAdd(Short);
	if (!Ptr.IsValid()) { Ptr = MakeShared<FEntry>(); }
	FEntry& E = *Ptr;
	const double Now = FPlatformTime::Seconds();
	if (E.bParsed && Now - E.CheckedAt < 2.0)
	{
		return E;
	}
	E.CheckedAt = Now;
	const FString Path = Dir() / (Short + TEXT(".json"));
	const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Path);
	const bool bExists = Stamp != FDateTime::MinValue();
	if (E.bParsed && bExists == E.bExists && Stamp == E.Stamp)
	{
		return E;
	}
	E.bParsed = true;
	E.bExists = bExists;
	E.Stamp = Stamp;
	FBRMapProfile P;
	P.ShortName = Short;
	P.MapPath = TEXT("/Game/Maps/") + Short;
	if (bExists)
	{
		FString Err;
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(Path, &Err);
		if (J.IsValid()) { Parse(J, P); }
		else { UE_LOG(LogBRMap, Error, TEXT("BRMAP profile %s: %s (using the defaults)"), *Path, *Err); }
	}
	E.P = P;
	UE_LOG(LogBRMap, Display, TEXT("BRMAP profile %s: %s"), *Short, *Summary(E.P));
	return E;
}

bool IsCampaignMap(const FBRMapProfile& P) { return P.bFromFile && !P.bMenuMap; }

// next world (travel): light / dress / post applied at its OnWorldBeginPlay
struct FNextEnv
{
	bool bSet = false;
	FString Map;
	FString Light;
	TArray<FString> Dress;
	FString Post;
};
FNextEnv GNextEnv;

TWeakObjectPtr<UWorld> GBenchErrWorld;

ACharacter* PlayerChar(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	return Pc ? Cast<ACharacter>(Pc->GetPawn()) : nullptr;
}
}

// ─── BRMap ──────────────────────────────────────────────────────────────────────────────────────────────────────────
FString BRMap::ShortName(const UWorld* W)
{
	if (!W)
	{
		return FString();
	}
	return UWorld::RemovePIEPrefix(FPackageName::GetShortName(W->GetOutermost()->GetName()));
}

const FBRMapProfile& BRMap::Profile(const UWorld* W)
{
	if (!BRMapLocal::ProfilesOn())
	{
		static FBRMapProfile Off;   // the pre-W14 behaviour on every map
		Off.ShortName = ShortName(W);
		return Off;
	}
	const FString S = ShortName(W);
	return BRMapLocal::Lookup(S.IsEmpty() ? FString(TEXT("Range_Main")) : S).P;
}

const FBRMapProfile* BRMap::FindProfile(const FString& Short)
{
	const BRMapLocal::FEntry& E = BRMapLocal::Lookup(Short);
	return E.bExists ? &E.P : nullptr;
}

TArray<FString> BRMap::ProfileNames()
{
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(BRMapLocal::Dir() / TEXT("*.json")), true, false);
	for (FString& F : Files) { F = FPaths::GetBaseFilename(F); }
	Files.Sort();
	return Files;
}

FString BRMap::MapPathOf(const FString& Short)
{
	if (const FBRMapProfile* P = FindProfile(Short))
	{
		return P->MapPath;
	}
	FString Long;
	if (FPackageName::SearchForPackageOnDisk(Short, &Long) && Long.StartsWith(TEXT("/Game/")))
	{
		return Long;
	}
	return Short.StartsWith(TEXT("/")) ? Short : FString();
}

FString BRMap::MenuMapName()
{
	for (const FString& N : ProfileNames())
	{
		const FBRMapProfile* P = FindProfile(N);
		if (P && P->bMenuMap) { return N; }
	}
	return TEXT("Range_Main");
}

bool BRMap::StreamingSettled(const UWorld* W)
{
	if (!W)
	{
		return false;
	}
	if (!BRMapLocal::ProfilesOn())
	{
		// rollback: the old gate (every streaming level loaded and visible; a map without sublevels never passes)
		bool bAll = W->GetStreamingLevels().Num() > 0;
		for (const ULevelStreaming* S : W->GetStreamingLevels()) { bAll &= S && S->IsLevelLoaded() && S->IsLevelVisible(); }
		return bAll;
	}
	for (const ULevelStreaming* L : W->GetStreamingLevels())
	{
		if (!L)
		{
			continue;
		}
		if (L->ShouldBeLoaded() && !L->IsLevelLoaded()) { return false; }
		if (L->ShouldBeLoaded() && L->ShouldBeVisible() && !L->IsLevelVisible()) { return false; }
	}
	return true;
}

FString BRMap::LevelShortName(const ULevelStreaming* L)
{
	return L ? UWorld::RemovePIEPrefix(FPackageName::GetShortName(L->GetWorldAssetPackageName())) : FString();
}

bool BRMap::LevelIn(const FString& Lvl, const TArray<FString>& Names)
{
	for (const FString& N : Names)
	{
		if (!N.IsEmpty() && Lvl.Contains(N)) { return true; }
	}
	return false;
}

APlayerStart* BRMap::FindBench(UWorld* W, bool bLoud)
{
	if (!W)
	{
		return nullptr;
	}
	static const FName BenchName(TEXT("Bench"));
	APlayerStart* Named = nullptr;
	APlayerStart* Any = nullptr;
	for (TActorIterator<APlayerStart> It(W); It; ++It)
	{
		APlayerStart* S = *It;
		Any = Any ? Any : S;
		if (S->PlayerStartTag == BenchName || S->Tags.Contains(BenchName))
		{
			return S;   // the tag works in cooked builds
		}
		if (!Named)
		{
			bool bName = S->GetName().Contains(TEXT("Bench"));
#if WITH_EDITOR
			bName |= S->GetActorLabel().Contains(TEXT("Bench"));   // Range_Main's PlayerStart_Bench (editor / uncooked -game only)
#endif
			if (bName) { Named = S; }
		}
	}
	if (!Named && bLoud && BRMapLocal::IsCampaignMap(Profile(W)) && BRMapLocal::GBenchErrWorld.Get() != W)
	{
		BRMapLocal::GBenchErrWorld = W;
		UE_LOG(LogBRMap, Error, TEXT("BRMAP %s: NO BENCH - no PlayerStart has PlayerStartTag or an actor tag 'Bench' (the bench post needs it; using %s)"), *ShortName(W),
		       Any ? *Any->GetName() : TEXT("the world origin"));
	}
	return Named ? Named : Any;
}

APlayerStart* BRMap::FindPost(UWorld* W, const FString& Id)
{
	if (!W || Id.IsEmpty())
	{
		return nullptr;
	}
	const FName Tag(*(TEXT("BRPost_") + Id));
	for (TActorIterator<APlayerStart> It(W); It; ++It)
	{
		if (It->PlayerStartTag == Tag || It->Tags.Contains(Tag))
		{
			return *It;
		}
	}
	return nullptr;
}

bool BRMap::MovePlayerToPost(UWorld* W, const FString& Id, FString* OutWhy)
{
	APlayerStart* S = FindPost(W, Id);
	ACharacter* Ch = BRMapLocal::PlayerChar(W);
	if (!S || !Ch)
	{
		if (OutWhy) { *OutWhy = !S ? FString::Printf(TEXT("no PlayerStart tagged BRPost_%s"), *Id) : TEXT("no player character"); }
		return false;
	}
	const FVector L = S->GetActorLocation();
	const float Half = Ch->GetCapsuleComponent() ? Ch->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() : 92.0f;
	FHitResult H;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRMapPost), false, Ch);
	double Z = L.Z;
	if (W->LineTraceSingleByChannel(H, L + FVector(0, 0, 60.0), L - FVector(0, 0, 600.0), ECC_Visibility, Q))
	{
		Z = H.ImpactPoint.Z + Half + 2.0;
	}
	const float Yaw = S->GetActorRotation().Yaw;
	Ch->SetActorLocationAndRotation(FVector(L.X, L.Y, Z), FRotator(0.0, Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (UCharacterMovementComponent* Cm = Ch->GetCharacterMovement()) { Cm->Velocity = FVector::ZeroVector; }
	if (APlayerController* Pc = Cast<APlayerController>(Ch->GetController())) { Pc->SetControlRotation(FRotator(0.0, Yaw, 0.0)); }
	UE_LOG(LogBRMap, Display, TEXT("BRMAP post %s: player at (%.0f, %.0f, %.0f) yaw %.0f"), *Id, L.X, L.Y, Z, Yaw);
	return true;
}

// ─── UBRMapSubsystem ────────────────────────────────────────────────────────────────────────────────────────────────
UBRMapSubsystem* UBRMapSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRMapSubsystem>() : nullptr;
}

void UBRMapSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
}

void UBRMapSubsystem::SetNextWorldEnv(const FString& Map, const FString& Light, const TArray<FString>& Dress, const FString& Post)
{
	BRMapLocal::GNextEnv.bSet = true;
	BRMapLocal::GNextEnv.Map = Map;
	BRMapLocal::GNextEnv.Light = Light;
	BRMapLocal::GNextEnv.Dress = Dress;
	BRMapLocal::GNextEnv.Post = Post;
}

void UBRMapSubsystem::ClearNextWorldEnv() { BRMapLocal::GNextEnv = BRMapLocal::FNextEnv(); }

void UBRMapSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	bBegun = true;
	const FBRMapProfile& P = BRMap::Profile(&InWorld);
	const FString Short = BRMap::ShortName(&InWorld);
	FString Light = P.DefaultLight;
	TArray<FString> Dress;
	FString Post;
	FString From = TEXT("profile");
	if (BRMapLocal::GNextEnv.bSet)
	{
		if (BRMapLocal::GNextEnv.Map.IsEmpty() || BRMapLocal::GNextEnv.Map.Equals(Short, ESearchCase::IgnoreCase))
		{
			if (!BRMapLocal::GNextEnv.Light.IsEmpty()) { Light = BRMapLocal::GNextEnv.Light; }
			Dress = BRMapLocal::GNextEnv.Dress;
			Post = BRMapLocal::GNextEnv.Post;
			From = TEXT("travel");
		}
		else
		{
			UE_LOG(LogBRMap, Warning, TEXT("BRMAP %s: the pending env was for %s (dropped)"), *Short, *BRMapLocal::GNextEnv.Map);
		}
		ClearNextWorldEnv();
	}
	UE_LOG(LogBRMap, Display, TEXT("BRMAP %s begin play: %d streaming levels, light '%s' dress [%s] post '%s' (%s)"), *Short, InWorld.GetStreamingLevels().Num(), *Light,
	       *FString::Join(Dress, TEXT(",")), *Post, *From);
	if (!Light.IsEmpty())
	{
		SetLight(Light, true);
	}
	else if (LightLevels().Num() > 0)
	{
		UE_LOG(LogBRMap, Error, TEXT("BRMAP %s: the map has light preset sublevels (%s) but the profile names no lighting.default"), *Short,
		       *FString::Join(LightLevels(), TEXT(",")));
	}
	for (const FString& D : Dress)
	{
		SetDress(D, true);
	}
	PendingPost = Post;
	PostT0 = -1.0;
	if (BRMapLocal::IsCampaignMap(P))
	{
		BRMap::FindBench(&InWorld, true);   // the loud error now, not at the first use
	}
}

ULevelStreaming* UBRMapSubsystem::FindSub(const FString& Suffix) const
{
	const UWorld* W = GetWorld();
	if (!W)
	{
		return nullptr;
	}
	for (ULevelStreaming* L : W->GetStreamingLevels())
	{
		if (L && BRMap::LevelShortName(L).EndsWith(Suffix, ESearchCase::IgnoreCase))
		{
			return L;
		}
	}
	return nullptr;
}

namespace BRMapLocal
{
TArray<FString> SubNames(const UWorld* W, const TCHAR* Key)
{
	TArray<FString> Out;
	if (!W)
	{
		return Out;
	}
	for (const ULevelStreaming* L : W->GetStreamingLevels())
	{
		const FString S = BRMap::LevelShortName(L);
		const int32 I = S.Find(Key, ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		if (I != INDEX_NONE && I + FCString::Strlen(Key) < S.Len())
		{
			Out.AddUnique(S.Mid(I + FCString::Strlen(Key)));
		}
	}
	return Out;
}
}

TArray<FString> UBRMapSubsystem::LightLevels() const { return BRMapLocal::SubNames(GetWorld(), TEXT("_Light_")); }
TArray<FString> UBRMapSubsystem::DressLevels() const { return BRMapLocal::SubNames(GetWorld(), TEXT("_Dress_")); }

bool UBRMapSubsystem::SetLight(const FString& Preset, bool bNow)
{
	ULevelStreaming* L = FindSub(TEXT("_Light_") + Preset);
	if (!L)
	{
		UE_LOG(LogBRMap, Error, TEXT("BRMAP %s: no light preset sublevel *_Light_%s (the map has: %s)"), *BRMap::ShortName(GetWorld()), *Preset,
		       *FString::Join(LightLevels(), TEXT(",")));
		return false;
	}
	if (L->IsA<ULevelStreamingAlwaysLoaded>())
	{
		UE_LOG(LogBRMap, Warning, TEXT("BRMAP %s: %s is Always Loaded (light presets must use the Blueprint streaming method)"), *BRMap::ShortName(GetWorld()),
		       *BRMap::LevelShortName(L));
	}
	const FString Cur = GetLight();
	for (const FString& Other : LightLevels())
	{
		if (Other.Equals(Preset, ESearchCase::IgnoreCase)) { continue; }
		ULevelStreaming* O = FindSub(TEXT("_Light_") + Other);
		if (O && (O->ShouldBeLoaded() || O->IsLevelLoaded()))
		{
			if (bNow)
			{
				O->SetShouldBeVisible(false);
				O->SetShouldBeLoaded(false);
			}
			else
			{
				OldLight = Other;   // dropped once the new preset is visible (FinishLightSwap)
			}
		}
	}
	L->SetShouldBeLoaded(true);
	L->SetShouldBeVisible(true);
	WantLight = Preset;
	bLightPending = true;
	UE_LOG(LogBRMap, Display, TEXT("BRMAP light %s -> %s (%s)"), Cur.IsEmpty() ? TEXT("-") : *Cur, *Preset, bNow ? TEXT("at load") : TEXT("streaming"));
	return true;
}

void UBRMapSubsystem::FinishLightSwap()
{
	if (!bLightPending)
	{
		return;
	}
	ULevelStreaming* L = FindSub(TEXT("_Light_") + WantLight);
	if (!L || !L->IsLevelVisible())
	{
		return;
	}
	bLightPending = false;
	// The night level provides the lights. The windows and lamp materials read the
	// world's collection instance and must switch on the same frame as the level.
	if (FindSub(TEXT("_Light_night")))
	{
		if (auto* Kit = BRMapLocal::KitLighting(GetWorld()))
		{
			Kit->SetScalarParameterValue(TEXT("NightFactor"), WantLight.Equals(TEXT("night"), ESearchCase::IgnoreCase) ? 1.f : 0.f);
		}
	}
	if (OldLight.IsEmpty()) { return; }
	for (const FString& Other : LightLevels())
	{
		if (Other.Equals(WantLight, ESearchCase::IgnoreCase)) { continue; }
		if (ULevelStreaming* O = FindSub(TEXT("_Light_") + Other))
		{
			if (O->ShouldBeLoaded() || O->IsLevelLoaded())
			{
				O->SetShouldBeVisible(false);
				O->SetShouldBeLoaded(false);
			}
		}
	}
	UE_LOG(LogBRMap, Display, TEXT("BRMAP light %s visible, %s unloading"), *WantLight, *OldLight);
	OldLight.Reset();
}

bool UBRMapSubsystem::SetDress(const FString& Variant, bool bOn)
{
	ULevelStreaming* L = FindSub(TEXT("_Dress_") + Variant);
	if (!L)
	{
		UE_LOG(LogBRMap, Error, TEXT("BRMAP %s: no dress sublevel *_Dress_%s (the map has: %s)"), *BRMap::ShortName(GetWorld()), *Variant,
		       *FString::Join(DressLevels(), TEXT(",")));
		return false;
	}
	L->SetShouldBeLoaded(bOn);
	L->SetShouldBeVisible(bOn);
	if (bOn) { DressOn.Add(Variant); }
	else { DressOn.Remove(Variant); }
	UE_LOG(LogBRMap, Display, TEXT("BRMAP dress %s %s"), *Variant, bOn ? TEXT("on") : TEXT("off"));
	return true;
}

FString UBRMapSubsystem::GetLight() const
{
	for (const FString& N : LightLevels())
	{
		const ULevelStreaming* L = FindSub(TEXT("_Light_") + N);
		if (L && L->IsLevelVisible() && (WantLight.IsEmpty() || N.Equals(WantLight, ESearchCase::IgnoreCase)))
		{
			return N;
		}
	}
	return FString();
}

TArray<FString> UBRMapSubsystem::GetDressOn() const { return DressOn.Array(); }

bool UBRMapSubsystem::PresetsSettled() const
{
	if (bLightPending) { return false; }
	if (!WantLight.IsEmpty())
	{
		const ULevelStreaming* L = FindSub(TEXT("_Light_") + WantLight);
		if (L && !L->IsLevelVisible()) { return false; }
		if (!OldLight.IsEmpty()) { return false; }
	}
	for (const FString& D : DressOn)
	{
		const ULevelStreaming* L = FindSub(TEXT("_Dress_") + D);
		if (L && !L->IsLevelVisible()) { return false; }
	}
	return true;
}

void UBRMapSubsystem::Tick(float DeltaTime)
{
	FinishLightSwap();
	if (!PendingPost.IsEmpty())
	{
		UWorld* W = GetWorld();
		ACharacter* Ch = BRMapLocal::PlayerChar(W);
		// the character first finds its floor at the bench (ABRWeaponCharacter::WaitForFloor: movement mode None until then)
		if (Ch && Ch->GetCharacterMovement() && Ch->GetCharacterMovement()->MovementMode != MOVE_None)
		{
			FString Why;
			if (!BRMap::MovePlayerToPost(W, PendingPost, &Why))
			{
				UE_LOG(LogBRMap, Error, TEXT("BRMAP %s: post %s: %s"), *BRMap::ShortName(W), *PendingPost, *Why);
			}
			PendingPost.Reset();
		}
		else if (W && W->GetTimeSeconds() > 60.0)
		{
			UE_LOG(LogBRMap, Warning, TEXT("BRMAP post %s: the player never stood (dropped)"), *PendingPost);
			PendingPost.Reset();
		}
	}
}

void UBRMapSubsystem::Describe(TArray<FString>& Out) const
{
	UWorld* W = GetWorld();
	const FBRMapProfile& P = BRMap::Profile(W);
	Out.Add(FString::Printf(TEXT("BRMAP info map=%s path=%s title='%s' profile: %s"), *BRMap::ShortName(W), W ? *UWorld::RemovePIEPrefix(W->GetOutermost()->GetName()) : TEXT("-"),
	                        *P.Title, *BRMapLocal::Summary(P)));
	const APlayerStart* B = BRMap::FindBench(W, false);
	Out.Add(FString::Printf(TEXT("BRMAP info bench: %s"), B ? *FString::Printf(TEXT("%s at (%.0f, %.0f, %.0f) tag '%s'"), *B->GetName(), B->GetActorLocation().X,
	                        B->GetActorLocation().Y, B->GetActorLocation().Z, *B->PlayerStartTag.ToString()) : TEXT("NONE")));
	TSet<FString> Seen;
	for (const auto& KV : P.PostsM)
	{
		Seen.Add(KV.Key);
		const APlayerStart* S = BRMap::FindPost(W, KV.Key);
		const FVector L = S ? S->GetActorLocation() : FVector::ZeroVector;
		const double Off = S ? FVector::Dist2D(L / 100.0, KV.Value) : 0.0;
		Out.Add(FString::Printf(TEXT("BRMAP info post %s: profile (%.1f, %.1f, %.1f) m -> %s"), *KV.Key, KV.Value.X, KV.Value.Y, KV.Value.Z,
		                        S ? *FString::Printf(TEXT("%s at (%.1f, %.1f, %.1f) m yaw %.0f%s"), *S->GetName(), L.X / 100.0, L.Y / 100.0, L.Z / 100.0, S->GetActorRotation().Yaw,
		                                             Off > 0.5 ? *FString::Printf(TEXT(" (%.1f m off the profile!)"), Off) : TEXT(""))
		                          : TEXT("MISSING (no PlayerStart tagged BRPost_<id>)")));
	}
	if (W)
	{
		for (TActorIterator<APlayerStart> It(W); It; ++It)
		{
			FString Tags = It->PlayerStartTag.ToString();
			for (const FName& T : It->Tags) { Tags += TEXT(",") + T.ToString(); }
			if (Tags.Contains(TEXT("BRPost_")))
			{
				const int32 I = Tags.Find(TEXT("BRPost_"));
				FString Id = Tags.Mid(I + 7);
				int32 C = INDEX_NONE;
				if (Id.FindChar(TEXT(','), C)) { Id = Id.Left(C); }
				if (!Seen.Contains(Id)) { Out.Add(FString::Printf(TEXT("BRMAP info post %s: in the map, NOT in the profile (%s)"), *Id, *It->GetName())); }
			}
		}
	}
	Out.Add(FString::Printf(TEXT("BRMAP info light: current '%s' wanted '%s' presets in map [%s] profile [%s] default '%s'"), *GetLight(), *WantLight,
	                        *FString::Join(LightLevels(), TEXT(",")), *FString::Join(P.LightPresets, TEXT(",")), *P.DefaultLight));
	if (const auto* Kit = BRMapLocal::KitLighting(W))
	{
		float Night = 0.f;
		if (Kit->GetScalarParameterValue(TEXT("NightFactor"), Night))
		{
			Out.Add(FString::Printf(TEXT("BRMAP info MPC_Kit.NightFactor=%.2f"), Night));
		}
	}
	Out.Add(FString::Printf(TEXT("BRMAP info dress: on [%s] in map [%s] profile [%s]"), *FString::Join(GetDressOn(), TEXT(",")), *FString::Join(DressLevels(), TEXT(",")),
	                        *FString::Join(P.Dress, TEXT(","))));
	if (W)
	{
		for (const ULevelStreaming* L : W->GetStreamingLevels())
		{
			if (!L) { continue; }
			Out.Add(FString::Printf(TEXT("BRMAP info level %s: %s, should load %d visible %d, loaded %d visible %d"), *BRMap::LevelShortName(L),
			                        L->IsA<ULevelStreamingAlwaysLoaded>() ? TEXT("always loaded") : TEXT("blueprint"), L->ShouldBeLoaded() ? 1 : 0, L->ShouldBeVisible() ? 1 : 0,
			                        L->IsLevelLoaded() ? 1 : 0, L->IsLevelVisible() ? 1 : 0));
		}
	}
	Out.Add(FString::Printf(TEXT("BRMAP info settled: streaming %d presets %d"), BRMap::StreamingSettled(W) ? 1 : 0, PresetsSettled() ? 1 : 0));
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRMapLocal
{
void Say(FOutputDevice& Ar, const FString& S)
{
	Ar.Log(*S);   // (console output: written to the log too)
}

/** Travel hook (W14 CORE slice 2: the campaign travel's loading screen). Default: a plain OpenLevel. */
TFunction<bool(UWorld*, const FString&, const FString&)>& TravelHook()
{
	static TFunction<bool(UWorld*, const FString&, const FString&)> H;
	return H;
}
}

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRMapInfo(TEXT("br.map.Info"), TEXT("br.map.Info: W14 CORE - the map's profile, bench, posts, light / dress presets, streaming levels."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		UBRMapSubsystem* M = UBRMapSubsystem::Get(W);
		if (!M) { BRMapLocal::Say(Ar, TEXT("BRMAP info: no map subsystem (not a game world)")); return; }
		TArray<FString> L;
		M->Describe(L);
		for (const FString& S : L) { BRMapLocal::Say(Ar, S); }
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRMapLight(TEXT("br.map.Light"), TEXT("br.map.Light <preset>: W14 CORE - streams <M>_Light_<preset> (the other light preset unloads once it is visible)."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRMapSubsystem* M = UBRMapSubsystem::Get(W);
		if (!M || A.Num() < 1) { BRMapLocal::Say(Ar, TEXT("usage: br.map.Light <preset>")); return; }
		BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Light %s -> %s"), *A[0], M->SetLight(A[0]) ? TEXT("streaming") : TEXT("no such preset")));
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRMapDress(TEXT("br.map.Dress"), TEXT("br.map.Dress <variant> [0|1]: W14 CORE - streams (1, default) or removes (0) <M>_Dress_<variant>."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRMapSubsystem* M = UBRMapSubsystem::Get(W);
		if (!M || A.Num() < 1) { BRMapLocal::Say(Ar, TEXT("usage: br.map.Dress <variant> [0|1]")); return; }
		const bool bOn = A.Num() < 2 || A[1] != TEXT("0");
		BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Dress %s %d -> %s"), *A[0], bOn ? 1 : 0, M->SetDress(A[0], bOn) ? TEXT("ok") : TEXT("no such variant")));
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRMapPost(TEXT("br.map.Post"), TEXT("br.map.Post <id>: W14 CORE - teleports the player to the PlayerStart tagged BRPost_<id>, facing +X."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (A.Num() < 1) { BRMapLocal::Say(Ar, TEXT("usage: br.map.Post <id>")); return; }
		FString Why;
		const bool bOk = BRMap::MovePlayerToPost(W, A[0], &Why);
		BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Post %s -> %s"), *A[0], bOk ? TEXT("ok") : *Why));
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRMapTravel(TEXT("br.map.Travel"), TEXT("br.map.Travel <short map name> [post]: W14 CORE - loads another map (its profile's default light preset), optionally standing at a post."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		if (!W || A.Num() < 1) { BRMapLocal::Say(Ar, TEXT("usage: br.map.Travel <short map name> [post]")); return; }
		const FString Short = FPackageName::GetShortName(A[0]);
		const FString Path = BRMap::MapPathOf(A[0]);
		const FString Post = A.Num() > 1 ? A[1] : FString();
		if (Path.IsEmpty() || !FPackageName::DoesPackageExist(Path))
		{
			BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Travel %s: unknown map (no Config/BRData/Maps/%s.json and no such package)"), *A[0], *Short));
			return;
		}
		if (BRMapLocal::TravelHook())
		{
			const bool bOk = BRMapLocal::TravelHook()(W, Short, Post);
			BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Travel %s (%s) post '%s' -> %s"), *Short, *Path, *Post, bOk ? TEXT("travelling (loading screen)") : TEXT("REFUSED (a travel is under way?)")));
			return;
		}
		UBRMapSubsystem::SetNextWorldEnv(Short, FString(), TArray<FString>(), Post);
		BRMapLocal::Say(Ar, FString::Printf(TEXT("BRMAP br.map.Travel %s (%s) post '%s' -> OpenLevel"), *Short, *Path, *Post));
		UGameplayStatics::OpenLevel(W, FName(*Path));
	}));

void BRMapSetTravelHook(TFunction<bool(UWorld*, const FString&, const FString&)> Hook)
{
	BRMapLocal::TravelHook() = MoveTemp(Hook);
}
