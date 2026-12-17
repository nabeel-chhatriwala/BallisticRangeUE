// BRCampaignTravel.cpp — W14 CORE: see BRCampaignTravel.h.
#include "Campaign/BRCampaignTravel.h"

#include "Campaign/BRCampaignSubsystem.h"
#include "Campaign/Runtime/BRCampaignRuntime.h"
#include "Data/BRGameData.h"
#include "Data/BRMapProfile.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "Game/BRModeSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Perf/BRPerfWarmup.h"
#include "Styling/CoreStyle.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/Images/SThrobber.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

#if __has_include("MoviePlayer.h")
#include "MoviePlayer.h"
#define BR_TRAVEL_MOVIE 1
#else
#define BR_TRAVEL_MOVIE 0
#endif

DEFINE_LOG_CATEGORY_STATIC(LogBRTravel, Log, All);
DEFINE_LOG_CATEGORY_STATIC(LogBRRun, Log, All);

extern int32 GBRHumanBuildsInFlight;   // Human/BRHumanTarget.cpp: people still building their sections / components

static TAutoConsoleVariable<int32> CVarBRCampaignTravel(TEXT("br.campaign.Travel"), 1,
	TEXT("W14 CORE: 1 = a mission runs on its own map (mission \"map\", \"post\", \"env.lighting\" / \"env.dress\"; loading screen; back to the menu map ")
	TEXT("afterwards). 0 = rollback: missions run on the current map (Range_Main), screens are never routed to another map."));
static TAutoConsoleVariable<float> CVarBRTravelCap(TEXT("br.campaign.TravelReadyCapS"), 30.0f,
	TEXT("W14 CORE: the loading screen stays at most this long after the map loaded (waiting for streaming, layout, warm-up, the mission's spawns)."));
static TAutoConsoleVariable<int32> CVarBRTravelMovie(TEXT("br.campaign.TravelMovie"), 1, TEXT("W14 CORE: 1 = MoviePlayer loading screen during LoadMap (when the module is linked)."));

namespace BRTravelLocal
{
bool GTravelling = false;
bool GLeaving = false;
bool GHold = false;
TWeakObjectPtr<UWorld> GHoldWorld;

FString JStr(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	FString S;
	if (O.IsValid()) { O->TryGetStringField(K, S); }
	return S;
}

UWorld* GameWorld(const UGameInstance* Gi)
{
	UWorld* W = Gi ? Gi->GetWorld() : nullptr;
	return W && W->IsGameWorld() ? W : nullptr;
}

const TCHAR* KindName(int32 K) { return K == 1 ? TEXT("mission") : K == 2 ? TEXT("menu") : K == 3 ? TEXT("map") : TEXT("none"); }

FString ScreenName(EBRScreen S)
{
	const UEnum* En = StaticEnum<EBRScreen>();
	return En ? En->GetNameStringByValue(static_cast<int64>(S)) : FString::FromInt(static_cast<int32>(S));
}
}

// ─── static API ─────────────────────────────────────────────────────────────────────────────────────────────────────
UBRCampaignTravel* UBRCampaignTravel::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	UGameInstance* Gi = W ? W->GetGameInstance() : nullptr;
	return Gi ? Gi->GetSubsystem<UBRCampaignTravel>() : nullptr;
}

bool UBRCampaignTravel::Enabled() { return CVarBRCampaignTravel.GetValueOnGameThread() != 0; }
bool UBRCampaignTravel::IsTravelling() { return BRTravelLocal::GTravelling; }
bool UBRCampaignTravel::IsLeaving() { return BRTravelLocal::GLeaving; }
bool UBRCampaignTravel::IsHolding(const UWorld* W) { return BRTravelLocal::GHold && W && BRTravelLocal::GHoldWorld.Get() == W; }

bool UBRCampaignTravel::PlanFor(const TSharedPtr<FJsonObject>& M, FBRMissionMapPlan& Out, FString* OutErr)
{
	using namespace BRTravelLocal;
	Out = FBRMissionMapPlan();
	auto Fail = [OutErr](const FString& E) { if (OutErr) { *OutErr = E; } return false; };
	if (!M.IsValid())
	{
		return Fail(TEXT("no mission"));
	}
	const FString Menu = BRMap::MenuMapName();
	Out.Map = JStr(M, TEXT("map"));
	if (Out.Map.IsEmpty()) { Out.Map = Menu; }
	const FBRMapProfile* P = BRMap::FindProfile(Out.Map);
	if (!P && !Out.Map.Equals(Menu, ESearchCase::IgnoreCase))
	{
		TArray<FString> Names = BRMap::ProfileNames();
		return Fail(FString::Printf(TEXT("map '%s': no Config/BRData/Maps/%s.json (maps: %s)"), *Out.Map, *Out.Map, *FString::Join(Names, TEXT(", "))));
	}
	Out.MapPath = BRMap::MapPathOf(Out.Map);
	if (Out.MapPath.IsEmpty())
	{
		return Fail(FString::Printf(TEXT("map '%s': no package path"), *Out.Map));
	}
	Out.Title = P && !P->Title.IsEmpty() ? P->Title : Out.Map;
	Out.Post = JStr(M, TEXT("post"));
	if (!Out.Post.IsEmpty() && (!P || !P->PostsM.Contains(Out.Post)))
	{
		TArray<FString> Ks;
		if (P) { P->PostsM.GetKeys(Ks); }
		return Fail(FString::Printf(TEXT("post '%s' is not in %s's profile posts (%s)"), *Out.Post, *Out.Map, *FString::Join(Ks, TEXT(", "))));
	}
	Out.Light = P ? P->DefaultLight : FString();
	const TSharedPtr<FJsonObject>* Env = nullptr;
	if (M->TryGetObjectField(TEXT("env"), Env) && Env && Env->IsValid())
	{
		const FString L = JStr(*Env, TEXT("lighting"));
		if (!L.IsEmpty())
		{
			if (!P || !P->LightPresets.ContainsByPredicate([&L](const FString& X) { return X.Equals(L, ESearchCase::IgnoreCase); }))
			{
				return Fail(FString::Printf(TEXT("env.lighting '%s' is not a light preset of %s (%s)"), *L, *Out.Map, P ? *FString::Join(P->LightPresets, TEXT(", ")) : TEXT("none")));
			}
			Out.Light = L;
		}
		TArray<FString> Dress;
		const TArray<TSharedPtr<FJsonValue>>* Da = nullptr;
		FString D1;
		if ((*Env)->TryGetArrayField(TEXT("dress"), Da) && Da)
		{
			for (const TSharedPtr<FJsonValue>& V : *Da) { FString S; if (V.IsValid() && V->TryGetString(S) && !S.IsEmpty()) { Dress.AddUnique(S); } }
		}
		else if ((*Env)->TryGetStringField(TEXT("dress"), D1) && !D1.IsEmpty())
		{
			Dress.Add(D1);
		}
		for (const FString& D : Dress)
		{
			if (!P || !P->Dress.ContainsByPredicate([&D](const FString& X) { return X.Equals(D, ESearchCase::IgnoreCase); }))
			{
				return Fail(FString::Printf(TEXT("env.dress '%s' is not a dress variant of %s (%s)"), *D, *Out.Map, P ? *FString::Join(P->Dress, TEXT(", ")) : TEXT("none")));
			}
		}
		Out.Dress = Dress;
	}
	return true;
}

bool UBRCampaignTravel::NeedsTravel(UWorld* W, const FBRMissionMapPlan& Plan, FString* OutWhy)
{
	const FString Cur = BRMap::ShortName(W);
	if (!Cur.Equals(Plan.Map, ESearchCase::IgnoreCase))
	{
		if (OutWhy) { *OutWhy = FString::Printf(TEXT("map %s -> %s"), *Cur, *Plan.Map); }
		return true;
	}
	const UBRMapSubsystem* Ms = UBRMapSubsystem::Get(W);
	const FString Light = Ms ? Ms->GetWantedLight() : FString();
	if (!Light.Equals(Plan.Light, ESearchCase::IgnoreCase))
	{
		if (OutWhy) { *OutWhy = FString::Printf(TEXT("light %s -> %s"), Light.IsEmpty() ? TEXT("-") : *Light, Plan.Light.IsEmpty() ? TEXT("-") : *Plan.Light); }
		return true;
	}
	TArray<FString> On = Ms ? Ms->GetDressOn() : TArray<FString>();
	TArray<FString> Want = Plan.Dress;
	for (FString& S : On) { S.ToLowerInline(); }
	for (FString& S : Want) { S.ToLowerInline(); }
	On.Sort();
	Want.Sort();
	if (On != Want)
	{
		if (OutWhy) { *OutWhy = FString::Printf(TEXT("dress [%s] -> [%s]"), *FString::Join(On, TEXT(",")), *FString::Join(Want, TEXT(","))); }
		return true;
	}
	return false;
}

bool UBRCampaignTravel::ShouldReturnToMenu(const UWorld* W)
{
	if (!Enabled() || !W || !W->IsGameWorld())
	{
		return false;
	}
	const FBRMapProfile& P = BRMap::Profile(W);
	return P.bFromFile && !P.bMenuMap;
}

// ─── requests ───────────────────────────────────────────────────────────────────────────────────────────────────────
bool UBRCampaignTravel::TravelForMission(UWorld* W, FName Mission, bool bForce, const TMap<FName, FString>& Opts, const FBRMissionMapPlan& Plan, const FString& MissionTitle)
{
	FReq R;
	R.Kind = EKind::Mission;
	R.Mission = Mission;
	R.bForce = bForce;
	R.Opts = Opts;
	R.Plan = Plan;
	R.Title = MissionTitle.IsEmpty() ? Mission.ToString() : MissionTitle;
	R.Sub = Plan.Title;
	return Begin(W, MoveTemp(R));
}

bool UBRCampaignTravel::ReturnToMenu(UWorld* W, EBRScreen Screen, FName Mission)
{
	if (State == EState::Leaving && Req.Kind == EKind::Menu)
	{
		Req.Screen = Screen;
		Req.ScreenMission = Mission;
		UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL return screen -> %s %s"), *BRTravelLocal::ScreenName(Screen), *Mission.ToString());
		return true;
	}
	FReq R;
	R.Kind = EKind::Menu;
	R.Screen = Screen;
	R.ScreenMission = Mission;
	R.Plan.Map = BRMap::MenuMapName();
	R.Plan.MapPath = BRMap::MapPathOf(R.Plan.Map);
	const FBRMapProfile* P = BRMap::FindProfile(R.Plan.Map);
	R.Plan.Title = P && !P->Title.IsEmpty() ? P->Title : R.Plan.Map;
	R.Title = R.Plan.Title;
	R.Sub = Screen == EBRScreen::Main ? TEXT("Main menu") : TEXT("Campaign");
	return Begin(W, MoveTemp(R));
}

bool UBRCampaignTravel::TravelToMap(UWorld* W, const FString& Short, const FString& Post)
{
	FReq R;
	R.Kind = EKind::Map;
	R.Plan.Map = Short;
	R.Plan.MapPath = BRMap::MapPathOf(Short);
	R.Plan.Post = Post;
	const FBRMapProfile* P = BRMap::FindProfile(Short);
	R.Plan.Light = P ? P->DefaultLight : FString();
	R.Plan.Title = P && !P->Title.IsEmpty() ? P->Title : Short;
	R.Title = R.Plan.Title;
	R.Sub = Post.IsEmpty() ? FString() : FString::Printf(TEXT("post %s"), *Post);
	return Begin(W, MoveTemp(R));
}

bool UBRCampaignTravel::TakeReturnScreen(const UWorld* W, EBRScreen& OutScreen, FName& OutMission)
{
	if (!bPendingScreen || !W || !BRMap::ShortName(W).Equals(Pending.Plan.Map, ESearchCase::IgnoreCase))
	{
		return false;
	}
	bPendingScreen = false;
	OutScreen = Pending.Screen;
	OutMission = Pending.ScreenMission;
	UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL return screen %s %s opened on %s"), *BRTravelLocal::ScreenName(OutScreen), *OutMission.ToString(), *BRMap::ShortName(W));
	return true;
}

bool UBRCampaignTravel::Begin(UWorld* W, FReq&& R)
{
	if (State != EState::Idle)
	{
		UE_LOG(LogBRTravel, Warning, TEXT("BRTRAVEL %s to %s refused: a travel (%s to %s) is under way"), BRTravelLocal::KindName(static_cast<int32>(R.Kind)), *R.Plan.Map,
		       BRTravelLocal::KindName(static_cast<int32>(Req.Kind)), *Req.Plan.Map);
		return false;
	}
	if (!W || R.Plan.MapPath.IsEmpty() || !FPackageName::DoesPackageExist(R.Plan.MapPath))
	{
		UE_LOG(LogBRTravel, Error, TEXT("BRTRAVEL %s: map %s (%s) does not exist"), BRTravelLocal::KindName(static_cast<int32>(R.Kind)), *R.Plan.Map, *R.Plan.MapPath);
		return false;
	}
	Req = MoveTemp(R);
	State = EState::Leaving;
	LeaveFrames = 0;
	T0 = FPlatformTime::Seconds();
	FromWorld = W;
	ToWorld.Reset();
	bCommitted = false;
	BRTravelLocal::GTravelling = true;
	BRTravelLocal::GLeaving = true;
	UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL begin %s: %s -> %s (%s) light '%s' dress [%s] post '%s'%s"), BRTravelLocal::KindName(static_cast<int32>(Req.Kind)), *BRMap::ShortName(W),
	       *Req.Plan.Map, *Req.Plan.MapPath, *Req.Plan.Light, *FString::Join(Req.Plan.Dress, TEXT(",")), *Req.Plan.Post,
	       Req.Kind == EKind::Mission ? *FString::Printf(TEXT(" mission %s"), *Req.Mission.ToString()) :
	       Req.Kind == EKind::Menu ? *FString::Printf(TEXT(" screen %s %s"), *BRTravelLocal::ScreenName(Req.Screen), *Req.ScreenMission.ToString()) : TEXT(""));
	// the running mode ends here (a mission restores the player's loadout); Free Range does not restart while leaving
	if (UBRModeSubsystem* Ms = W->GetSubsystem<UBRModeSubsystem>())
	{
		if (!Ms->GetActiveMode().IsNone() && Ms->GetActiveMode() != FName("free"))
		{
			Ms->EndMode(false);
		}
	}
	ShowOverlay(true);
	SetStatus(TEXT("Loading"));
	return true;
}

// ─── lifecycle ──────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignTravel::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	HPre = FCoreUObjectDelegates::PreLoadMap.AddUObject(this, &UBRCampaignTravel::OnPreLoadMap);
	HPost = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UBRCampaignTravel::OnPostLoadMap);
	FParse::Value(FCommandLine::Get(), TEXT("BRMission="), BootMission);
	LoadScript();
	// br.map.Travel goes through the loading screen
	TWeakObjectPtr<UBRCampaignTravel> Weak(this);
	BRMapSetTravelHook([Weak](UWorld* W, const FString& Short, const FString& Post) -> bool
	{
		UBRCampaignTravel* T = Weak.Get();
		return T && T->TravelToMap(W, Short, Post);
	});
}

void UBRCampaignTravel::Deinitialize()
{
	FCoreUObjectDelegates::PreLoadMap.Remove(HPre);
	FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(HPost);
	BRMapSetTravelHook(nullptr);
	ShowOverlay(false);
	BRTravelLocal::GTravelling = BRTravelLocal::GLeaving = BRTravelLocal::GHold = false;
	Super::Deinitialize();
}

void UBRCampaignTravel::OnPreLoadMap(const FString& MapName)
{
	if (State == EState::Loading)
	{
		UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL LoadMap %s (%.2f s after the click)"), *MapName, FPlatformTime::Seconds() - T0);
	}
}

void UBRCampaignTravel::OnPostLoadMap(UWorld* W)
{
	if (State != EState::Loading)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	LoadEndT = Now;
	ArriveT = Now;
	ToWorld = W;
	State = EState::Arrived;
	BRTravelLocal::GLeaving = false;
	const FString Got = BRMap::ShortName(W);
	if (!W || !Got.Equals(Req.Plan.Map, ESearchCase::IgnoreCase))
	{
		UE_LOG(LogBRTravel, Error, TEXT("BRTRAVEL loaded %s, expected %s (load failed?)"), W ? *Got : TEXT("nothing"), *Req.Plan.Map);
	}
	UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL loaded %s in %.2f s"), *Got, Now - T0);
	if (Req.Kind == EKind::Menu)
	{
		Pending = Req;
		bPendingScreen = true;
	}
	if (Req.Kind == EKind::Mission)
	{
		BRTravelLocal::GHold = true;   // the mission begins held (spawns pump, its clock waits)
		BRTravelLocal::GHoldWorld = W;
	}
	SetStatus(TEXT("Preparing the area"));
}

void UBRCampaignTravel::Tick(float DeltaTime)
{
	UWorld* W = BRTravelLocal::GameWorld(GetGameInstance());
	TickScript(W);
	TickBootMission(W);
	switch (State)
	{
	case EState::Idle:
		break;
	case EState::Leaving:
	{
		++LeaveFrames;
		UWorld* From = FromWorld.Get();
		if (!From)
		{
			Finish(TEXT("the world went away before the travel"));
			break;
		}
		if (LeaveFrames < 3 || FPlatformTime::Seconds() - T0 < 0.05)
		{
			break;   // the overlay is drawn at least once before the blocking load
		}
		UBRMapSubsystem::SetNextWorldEnv(Req.Plan.Map, Req.Plan.Light, Req.Plan.Dress, Req.Kind == EKind::Map ? Req.Plan.Post : FString());
		bool bMovie = false;
#if BR_TRAVEL_MOVIE
		if (CVarBRTravelMovie.GetValueOnGameThread() != 0 && FApp::CanEverRender() && IsMoviePlayerEnabled() && GetMoviePlayer())
		{
			FLoadingScreenAttributes A;
			A.bAutoCompleteWhenLoadingCompletes = true;
			A.MinimumLoadingScreenDisplayTime = 0.0f;
			A.WidgetLoadingScreen = MakeLoadingWidget(true);
			GetMoviePlayer()->SetupLoadingScreen(A);
			bMovie = true;
		}
#endif
		State = EState::Loading;
		UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL open %s (%s)%s"), *Req.Plan.Map, *Req.Plan.MapPath, bMovie ? TEXT(" + MoviePlayer loading screen") : TEXT(" (no MoviePlayer screen)"));
		UGameplayStatics::OpenLevel(From, FName(*Req.Plan.MapPath), true);
		break;
	}
	case EState::Loading:
		if (FPlatformTime::Seconds() - T0 > 180.0)
		{
			Finish(TEXT("the map never loaded (180 s)"));
		}
		break;
	case EState::Arrived:
		TickArrived(ToWorld.Get());
		break;
	}
}

void UBRCampaignTravel::TickArrived(UWorld* W)
{
	if (!W)
	{
		Finish(TEXT("the new world went away"));
		return;
	}
	if (!W->HasBegunPlay())
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	FBRCampaignRuntime* R = FBRCampaignRuntime::Of(W);
	if (Req.Kind == EKind::Mission && !bCommitted)
	{
		bCommitted = true;
		if (!R || !R->Commit(Req.Mission, Req.bForce, Req.Opts))
		{
			UE_LOG(LogBRTravel, Error, TEXT("BRTRAVEL mission %s could not start on %s"), *Req.Mission.ToString(), *BRMap::ShortName(W));
			Finish(TEXT("commit failed"));
			return;
		}
	}
	if (Req.Kind == EKind::Mission && !InputPc.IsValid())
	{
		if (APlayerController* Pc = W->GetFirstPlayerController())   // no walking / looking behind the loading screen
		{
			Pc->SetIgnoreMoveInput(true);
			Pc->SetIgnoreLookInput(true);
			InputPc = Pc;
		}
	}
	const UBRMapSubsystem* Map = UBRMapSubsystem::Get(W);
	const UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
	const UBRPerfWarmup* Warm = W->GetSubsystem<UBRPerfWarmup>();
	const bool bStream = BRMap::StreamingSettled(W) && (!Map || Map->PresetsSettled());
	const bool bSpawn = Sp && Sp->IsWorldReady();
	// the warm-up (shaders / assets of the whole game) is waited for before a mission only; the menu map opens its menu sooner
	const bool bWarm = Req.Kind != EKind::Mission || !Warm || !Warm->IsActive() || Warm->IsDone();
	bool bMission = true;
	int32 Queue = 0;
	if (Req.Kind == EKind::Mission)
	{
		const FBRCampaignMission* M = R ? R->Active : nullptr;
		Queue = M ? M->QueuedSpawns() : 0;
		bMission = M && M->HasBegun() && Queue == 0 && GBRHumanBuildsInFlight == 0;
	}
	const FString Status = !bStream ? TEXT("Streaming the area") : !bSpawn ? TEXT("Placing the scene") : !bMission ? FString::Printf(TEXT("Bringing in the people (%d)"), Queue + GBRHumanBuildsInFlight)
	                       : !bWarm ? TEXT("Warming up") : TEXT("Ready");
	SetStatus(Status);
	const double Cap = FMath::Max(1.0, static_cast<double>(CVarBRTravelCap.GetValueOnGameThread()));
	if (bStream && bSpawn && bWarm && bMission)
	{
		Finish(TEXT("ready"));
	}
	else if (Now - ArriveT > Cap)
	{
		UE_LOG(LogBRTravel, Warning, TEXT("BRTRAVEL %s not ready after %.0f s (streaming %d, layout %d, warm-up %d, mission %d queue %d builds %d): releasing"), *BRMap::ShortName(W), Cap,
		       bStream ? 1 : 0, bSpawn ? 1 : 0, bWarm ? 1 : 0, bMission ? 1 : 0, Queue, GBRHumanBuildsInFlight);
		Finish(TEXT("cap"));
	}
}

void UBRCampaignTravel::Finish(const TCHAR* Why)
{
	const double Now = FPlatformTime::Seconds();
	UWorld* W = ToWorld.Get();
	UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL done %s %s: %s - total %.2f s (load %.2f s, settle %.2f s)%s"), BRTravelLocal::KindName(static_cast<int32>(Req.Kind)), *Req.Plan.Map, Why,
	       Now - T0, LoadEndT > 0.0 ? LoadEndT - T0 : 0.0, LoadEndT > 0.0 ? Now - LoadEndT : 0.0,
	       Req.Kind == EKind::Mission ? *FString::Printf(TEXT(", mission %s released"), *Req.Mission.ToString()) : TEXT(""));
	BRTravelLocal::GHold = false;
	BRTravelLocal::GHoldWorld.Reset();
	if (APlayerController* Pc = InputPc.Get())
	{
		Pc->SetIgnoreMoveInput(false);
		Pc->SetIgnoreLookInput(false);
	}
	InputPc.Reset();
	BRTravelLocal::GLeaving = false;
	BRTravelLocal::GTravelling = false;
	ShowOverlay(false);
	State = EState::Idle;
	LoadEndT = 0.0;
	(void)W;
	Req = FReq();
}

// ─── loading screen ─────────────────────────────────────────────────────────────────────────────────────────────────
TSharedRef<SWidget> UBRCampaignTravel::MakeLoadingWidget(bool bForMovie)
{
	TSharedPtr<STextBlock> St;
	TSharedRef<SWidget> W = SNew(SBorder)
		.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
		.BorderBackgroundColor(FLinearColor(0.018f, 0.02f, 0.024f, 1.0f))
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Center)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 10.f)
			[
				SNew(STextBlock).Text(FText::FromString(Req.Title)).Font(FCoreStyle::GetDefaultFontStyle("Bold", 30)).ColorAndOpacity(FLinearColor(0.92f, 0.9f, 0.84f))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 28.f)
			[
				SNew(STextBlock).Text(FText::FromString(Req.Sub)).Font(FCoreStyle::GetDefaultFontStyle("Regular", 16)).ColorAndOpacity(FLinearColor(0.6f, 0.62f, 0.6f))
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 14.f)
			[
				SNew(SCircularThrobber).Radius(14.f)
			]
			+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Center)
			[
				SAssignNew(St, STextBlock).Text(FText::FromString(bForMovie ? FString(TEXT("Loading")) : LastStatus)).Font(FCoreStyle::GetDefaultFontStyle("Regular", 12))
				.ColorAndOpacity(FLinearColor(0.45f, 0.47f, 0.46f))
			]
		];
	if (!bForMovie)
	{
		StatusText = St;
	}
	return W;
}

void UBRCampaignTravel::ShowOverlay(bool bOn)
{
	UGameViewportClient* Vp = GEngine ? GEngine->GameViewport : nullptr;
	if (!bOn)
	{
		if (Overlay.IsValid() && Vp) { Vp->RemoveViewportWidgetContent(Overlay.ToSharedRef()); }
		Overlay.Reset();
		StatusText.Reset();
		return;
	}
	if (Overlay.IsValid() || !Vp || !FApp::CanEverRender() || !FSlateApplication::IsInitialized())
	{
		return;
	}
	Overlay = MakeLoadingWidget(false);
	Vp->AddViewportWidgetContent(Overlay.ToSharedRef(), 2000);
}

void UBRCampaignTravel::SetStatus(const FString& S)
{
	if (S == LastStatus)
	{
		return;
	}
	LastStatus = S;
	if (StatusText.IsValid()) { StatusText->SetText(FText::FromString(S)); }
	if (State == EState::Arrived)
	{
		UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL status: %s (%.2f s after the load)"), *S, FPlatformTime::Seconds() - ArriveT);
	}
}

void UBRCampaignTravel::Describe(TArray<FString>& Out) const
{
	static const TCHAR* States[] = {TEXT("idle"), TEXT("leaving"), TEXT("loading"), TEXT("arrived")};
	Out.Add(FString::Printf(TEXT("BRTRAVEL info: enabled %d, state %s, kind %s, map %s, mission %s, hold %d, pending screen %s, boot mission '%s', script %s (segment %d of %d)"),
	                        Enabled() ? 1 : 0, States[static_cast<int32>(State)], BRTravelLocal::KindName(static_cast<int32>(Req.Kind)), *Req.Plan.Map, *Req.Mission.ToString(),
	                        BRTravelLocal::GHold ? 1 : 0, bPendingScreen ? *BRTravelLocal::ScreenName(Pending.Screen) : TEXT("-"), *BootMission, bScriptOn ? TEXT("GI runner") : TEXT("off"),
	                        ScriptSeg, Script.Num()));
}

// ─── -BRMission=<id> ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRCampaignTravel::TickBootMission(UWorld* W)
{
	if (bBootDone || BootMission.IsEmpty() || !W || !W->HasBegunPlay() || State != EState::Idle)
	{
		return;
	}
	const UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
	if (!Sp || !Sp->IsWorldReady() || W->GetTimeSeconds() < 2.0)
	{
		return;
	}
	bBootDone = true;
	UBRCampaignSubsystem* C = UBRCampaignSubsystem::Get(W);
	const bool bOk = C && C->StartMission(FName(*BootMission), true);
	UE_LOG(LogBRTravel, Display, TEXT("BRTRAVEL -BRMission=%s -> %s"), *BootMission, bOk ? TEXT("started") : TEXT("REFUSED"));
}

// ─── -BRScript runner (session level) ───────────────────────────────────────────────────────────────────────────────
void UBRCampaignTravel::LoadScript()
{
	// Lines "<seconds> <console command>"; "#" comments. "@map <ShortName>" starts a segment that runs in the next world of that
	// map; its lines count from the end of the loading screen ("@ready", the default) or from the world's begin play after
	// "@load". The lines before the first "@map" run in the first world, in world seconds (as the old per-world runner).
	FString Path;
	if (FParse::Param(FCommandLine::Get(), TEXT("BRScriptWorld")) || !FParse::Value(FCommandLine::Get(), TEXT("BRScript="), Path))
	{
		return;   // no script, or the old per-world runner (UBRShotSubsystem)
	}
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *Path))
	{
		UE_LOG(LogBRRun, Warning, TEXT("BRScript %s: cannot read"), *Path);
		return;
	}
	Script.Reset();
	Script.AddDefaulted();
	bool bLoad = true;
	int32 N = 0;
	for (const FString& Raw : Lines)
	{
		const FString L = Raw.TrimStartAndEnd();
		if (L.IsEmpty() || L.StartsWith(TEXT("#")))
		{
			continue;
		}
		if (L.StartsWith(TEXT("@map")))
		{
			FSegment& S = Script.AddDefaulted_GetRef();
			S.Map = L.Mid(4).TrimStartAndEnd();
			bLoad = false;
			continue;
		}
		if (L == TEXT("@load")) { bLoad = true; continue; }
		if (L == TEXT("@ready")) { bLoad = false; continue; }
		FString T, C;
		if (L.Split(TEXT(" "), &T, &C))
		{
			FLine Ln;
			Ln.T = FCString::Atod(*T);
			Ln.Cmd = C.TrimStartAndEnd();
			Ln.bLoad = bLoad;
			Script.Last().Lines.Add(MoveTemp(Ln));
			++N;
		}
	}
	bScriptOn = true;
	ScriptSeg = -1;
	UE_LOG(LogBRRun, Display, TEXT("BRScript %s: %d commands in %d segments (session runner, W14 CORE: '@map <name>' segments run in the next world of that map)"), *Path, N, Script.Num());
}

void UBRCampaignTravel::TickScript(UWorld* W)
{
	if (!bScriptOn || !W || !W->HasBegunPlay())
	{
		return;
	}
	if (ScriptWorld.Get() != W)
	{
		// a new world: its segment is the next one if that is for this map
		const bool bFirst = ScriptSeg < 0;
		if (ScriptActive && Script.IsValidIndex(ScriptSeg) && Script[ScriptSeg].Lines.Num() > 0)
		{
			UE_LOG(LogBRRun, Warning, TEXT("BRScript: %d commands of segment %d never ran (the world changed; put them after an '@map <name>' line)"), Script[ScriptSeg].Lines.Num(), ScriptSeg);
			Script[ScriptSeg].Lines.Reset();
		}
		ScriptWorld = W;
		ScriptActive = false;
		const int32 Next = bFirst ? 0 : ScriptSeg + 1;
		const FString Short = BRMap::ShortName(W);
		if (Script.IsValidIndex(Next) && (Next == 0 || Script[Next].Map.Equals(Short, ESearchCase::IgnoreCase)))
		{
			ScriptSeg = Next;
			ScriptActive = true;
			ScriptLoadT0 = Next == 0 ? 0.0 : W->GetTimeSeconds();
			ScriptReadyT0 = -1.0;
			UE_LOG(LogBRRun, Display, TEXT("BRScript segment %d (%s) on %s at world %.2f s: %d commands"), ScriptSeg, Next == 0 ? TEXT("start") : *Script[ScriptSeg].Map, *Short,
			       W->GetTimeSeconds(), Script[ScriptSeg].Lines.Num());
		}
		else
		{
			UE_LOG(LogBRRun, Display, TEXT("BRScript: world %s runs no segment (next: %s)"), *Short,
			       Script.IsValidIndex(Next) ? *FString::Printf(TEXT("%d for %s"), Next, *Script[Next].Map) : TEXT("none"));
		}
	}
	if (!ScriptActive || !Script.IsValidIndex(ScriptSeg))
	{
		return;
	}
	const double T = W->GetTimeSeconds();
	if (ScriptReadyT0 < 0.0 && !IsTravelling())
	{
		ScriptReadyT0 = T;
		if (ScriptSeg > 0) { UE_LOG(LogBRRun, Display, TEXT("BRScript segment %d: the loading screen went at world %.2f s"), ScriptSeg, T); }
	}
	TArray<FLine>& L = Script[ScriptSeg].Lines;
	for (int32 I = 0; I < L.Num(); ++I)
	{
		const double Base = L[I].bLoad ? ScriptLoadT0 : ScriptReadyT0;
		if (Base < 0.0 || Base + L[I].T > T)
		{
			continue;
		}
		const FString Cmd = L[I].Cmd;
		L.RemoveAt(I--);
		if (ScriptSeg == 0) { UE_LOG(LogBRRun, Display, TEXT("br.At %.2f s: %s"), T, *Cmd); }
		else { UE_LOG(LogBRRun, Display, TEXT("br.At %.2f s: %s (segment %d, +%.2f s)"), T, *Cmd, ScriptSeg, T - Base); }
		APlayerController* Pc = W->GetFirstPlayerController();
		if (Pc)
		{
			Pc->ConsoleCommand(Cmd, true);
		}
		else if (GEngine)
		{
			GEngine->Exec(W, *Cmd);
		}
		if (ScriptWorld.Get() != W || !bScriptOn || !ScriptActive)
		{
			break;
		}
	}
}

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRTravelMenu(TEXT("br.travel.Menu"),
	TEXT("br.travel.Menu [Main|Campaign|Briefing <mission>]: W14 CORE - back to the menu map (loading screen) opening that screen (what the menus do on a mission map)."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W, FOutputDevice& Ar)
	{
		UBRCampaignTravel* T = UBRCampaignTravel::Get(W);
		EBRScreen S = EBRScreen::Campaign;
		if (A.Num() > 0)
		{
			const UEnum* En = StaticEnum<EBRScreen>();
			const int64 V = En ? En->GetValueByNameString(A[0]) : INDEX_NONE;
			if (V != INDEX_NONE) { S = static_cast<EBRScreen>(V); }
		}
		const FName M = A.Num() > 1 ? FName(*A[1]) : NAME_None;
		const bool bOk = T && T->ReturnToMenu(W, S, M);
		Ar.Logf(TEXT("BRTRAVEL menu %s %s: %s"), *BRTravelLocal::ScreenName(S), *M.ToString(), bOk ? TEXT("travelling") : TEXT("REFUSED"));
	}));

static FAutoConsoleCommandWithWorldArgsAndOutputDevice GBRTravelInfo(TEXT("br.travel.Info"), TEXT("br.travel.Info: W14 CORE - the campaign travel state (loading screen, hold, pending return screen, script runner)."),
	FConsoleCommandWithWorldArgsAndOutputDeviceDelegate::CreateLambda([](const TArray<FString>&, UWorld* W, FOutputDevice& Ar)
	{
		UBRCampaignTravel* T = UBRCampaignTravel::Get(W);
		if (!T) { Ar.Log(TEXT("BRTRAVEL info: no travel subsystem")); return; }
		TArray<FString> L;
		T->Describe(L);
		for (const FString& S : L) { Ar.Log(*S); }
	}));
