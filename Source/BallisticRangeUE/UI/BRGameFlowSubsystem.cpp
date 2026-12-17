// BRGameFlowSubsystem.cpp -- UI agent (wave 6). Game flow (main menu over a fly-by, pause, results), the input pre-processor,
// the Slate menu + HUD overlay hosting, and UBRSettingsSubsystem (settings.json, quality / audio / display). See
// Destruction/CONTRACT.md "WAVE 6" and UI/SBR*.h.
#include "UI/BRGameFlowSubsystem.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Campaign/BRCampaignTravel.h"   // W14 CORE

#include "Ask/BRAskSubsystem.h"
#include "AudioDevice.h"
#include "AudioDeviceHandle.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Engine/Console.h"
#include "Engine/Engine.h"
#include "InputKeyEventArgs.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/GameUserSettings.h"
#include "GameFramework/HUD.h"
#include "GameFramework/PlayerController.h"
#include "Game/BRModeSubsystem.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformApplicationMisc.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Perf/BRPerfGovernor.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"
#include "UI/BRCampaignUi.h"
#include "UI/SBRGameHud.h"
#include "UI/SBRMenu.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Widgets/SViewport.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRUI, Log, All);

// ─── automation detection ───────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
bool CmdHas(const TCHAR* Param) { return FParse::Param(FCommandLine::Get(), Param); }

/** True for runs that must start straight into play: scripts, destruction / boom / water tests, labs, headless, unattended, benches. */
bool ComputeAutomation()
{
	static const TCHAR* Explicit[] = {TEXT("BRScript"), TEXT("BRDestTest"), TEXT("BRLab"), TEXT("nullrhi"), TEXT("unattended"), TEXT("BRNoMenu"), TEXT("ExecCmds"),
	                                  TEXT("BRBoomTest"), TEXT("BRWaterTest"), TEXT("BRWeaponAutotest"), TEXT("BRWeaponAutotest2"), TEXT("BRWeaponAutotest3"), TEXT("BRToDShots")};
	for (const TCHAR* P : Explicit) { if (CmdHas(P)) { return true; } }
	// any other -BR...Test / Auto / Suite / Bench / Shots switch is a test harness too
	TArray<FString> Tokens;
	FString(FCommandLine::Get()).ParseIntoArray(Tokens, TEXT(" "), true);
	for (const FString& Tk : Tokens)
	{
		if (!(Tk.StartsWith(TEXT("-BR")) || Tk.StartsWith(TEXT("-br")))) { continue; }
		if (Tk.StartsWith(TEXT("-BRMenu"))) { continue; }
		if (Tk.Contains(TEXT("Test")) || Tk.Contains(TEXT("Auto")) || Tk.Contains(TEXT("Suite")) || Tk.Contains(TEXT("Bench")) || Tk.Contains(TEXT("Shots")) || Tk.Contains(TEXT("Script"))) { return true; }
	}
	return GIsAutomationTesting || IsRunningCommandlet() || IsRunningDedicatedServer();
}
bool HasValue(const TCHAR* Prefix) { FString Tmp; return FParse::Value(FCommandLine::Get(), Prefix, Tmp); }
}

bool UBRSettingsSubsystem::IsAutomationRun()
{
	static const bool bAuto = ComputeAutomation();
	return bAuto;
}

// ─── input pre-processor: Esc / menu keys ────────────────────────────────────────────────────────────────────────────────
class FBRMenuInput : public IInputProcessor
{
public:
	TWeakObjectPtr<UBRGameFlowSubsystem> Owner;

	virtual void Tick(const float, FSlateApplication&, TSharedRef<ICursor>) override {}
	virtual bool HandleKeyDownEvent(FSlateApplication&, const FKeyEvent& E) override
	{
		UBRGameFlowSubsystem* F = Owner.Get();
		if (!F) { return false; }
		if (UBRAskSubsystem* Ask = UBRAskSubsystem::Get(F))
		{
			if (Ask->IsChatOpen()) { return false; }   // the chat keeps Esc (and every other key) while it is open
		}
		if (GEngine && GEngine->GameViewport && GEngine->GameViewport->ViewportConsole && GEngine->GameViewport->ViewportConsole->ConsoleActive()) { return false; }
		// A key intended for the loading screen must not activate a menu row underneath it.
		if (UBRCampaignTravel::IsTravelling() && F->IsMenuOpen()) { return true; }
		const FKey K = E.GetKey();
		if (F->IsMenuOpen())
		{
			if (E.IsRepeat() && (K == EKeys::Escape || K == EKeys::Enter || K == EKeys::SpaceBar)) { return true; }
			return F->HandleMenuKey(K);
		}
		if (K == EKeys::Escape && !E.IsRepeat() && F->CanOpenPause())
		{
			F->Open(EBRScreen::Pause);
			return true;
		}
		// LEAD 2026-11-28 (user: "show the button layout"): F2 opens the Controls screen straight from play (Esc returns)
		if (K == EKeys::F2 && !E.IsRepeat() && F->CanOpenPause())
		{
			F->Open(EBRScreen::Controls);
			return true;
		}
		return false;
	}
	virtual const TCHAR* GetDebugName() const override { return TEXT("BRMenuInput"); }
};

// ─── UBRGameFlowSubsystem ───────────────────────────────────────────────────────────────────────────────────────────────
UBRGameFlowSubsystem* UBRGameFlowSubsystem::Get(const UObject* WorldContext)
{
	const UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRGameFlowSubsystem>() : nullptr;
}

void UBRGameFlowSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	Collection.InitializeDependency<UBRModeSubsystem>();
	const bool bHasScreen = FParse::Value(FCommandLine::Get(), TEXT("BRMenu="), StartScreenName);   // not inside the || (it would short-circuit)
	const bool bForce = CmdHas(TEXT("BRMenuTest")) || bHasScreen;
	bDemo = CmdHas(TEXT("BRMenuTest"));
	bUiEnabled = bForce || !UBRSettingsSubsystem::IsAutomationRun();
	if (!FApp::CanEverRender() || !FSlateApplication::IsInitialized() || !GetWorld() || !GetWorld()->IsGameWorld()) { bUiEnabled = false; }
	if (bForce && CmdHas(TEXT("BRMenuNoPause"))) { bNoPause = true; }
	if (bDemo) { bNoPause = true; }
}

void UBRGameFlowSubsystem::Deinitialize()
{
	if (InputProc.IsValid() && FSlateApplication::IsInitialized()) { FSlateApplication::Get().UnregisterInputPreProcessor(InputProc); }
	InputProc.Reset();
	if (UBRModeSubsystem* M = UBRModeSubsystem::Get(this)) { M->OnModeFinished.Remove(ModeFinishedHandle); }
	if (GEngine && GEngine->GameViewport)
	{
		if (Menu.IsValid()) { GEngine->GameViewport->RemoveViewportWidgetContent(Menu.ToSharedRef()); }
		if (Hud.IsValid()) { GEngine->GameViewport->RemoveViewportWidgetContent(Hud.ToSharedRef()); }
	}
	Menu.Reset();
	Hud.Reset();
	if (FlyCam.IsValid()) { FlyCam->Destroy(); }
	Super::Deinitialize();
}

void UBRGameFlowSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(this))
	{
		S->ApplyToWorld(&InWorld);
		S->ApplyDisplayAtStart();
		S->OnSettingsChanged.AddWeakLambda(this, [this]() { if (Hud.IsValid()) { Hud->bShowFps = UBRSettingsSubsystem::Get(this)->GetSettings().bShowFps; } });
	}
	if (UBRModeSubsystem* M = UBRModeSubsystem::Get(this)) { ModeFinishedHandle = M->OnModeFinished.AddUObject(this, &UBRGameFlowSubsystem::OnModeFinished); }
	if (bUiEnabled && !UBRSettingsSubsystem::IsAutomationRun() && GEngine)
	{
		GEngine->bEnableOnScreenDebugMessages = false;   // normal play: no engine debug text ("DisableAllScreenMessages to suppress", "Preparing Static Meshes")
		// LEAD 2026-11-28: the flag above does not hide the engine's own screen messages (shader / mesh / texture "Preparing ...",
		// streaming-pool and lighting warnings drawn in red / yellow at the top left), which the user read as "a bunch of errors".
		GEngine->Exec(&InWorld, TEXT("DisableAllScreenMessages"));
	}
	if (bUiEnabled)
	{
		EnsureWidgets();
		InputProc = MakeShared<FBRMenuInput>();
		InputProc->Owner = this;
		FSlateApplication::Get().RegisterInputPreProcessor(InputProc);
	}
}

void UBRGameFlowSubsystem::EnsureWidgets()
{
	if (bWidgetsAdded || !GEngine || !GEngine->GameViewport) { return; }
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
	SBRGameHud::FLayout L;
	L.PanelTop = static_cast<float>(BRData::Num(J, TEXT("hud.modePanel.top"), L.PanelTop));
	L.PanelRight = static_cast<float>(BRData::Num(J, TEXT("hud.modePanel.right"), L.PanelRight));
	L.PanelWidth = static_cast<float>(BRData::Num(J, TEXT("hud.modePanel.width"), L.PanelWidth));
	L.PromptY = static_cast<float>(BRData::Num(J, TEXT("hud.promptY"), L.PromptY));
	L.ToastTop = static_cast<float>(BRData::Num(J, TEXT("hud.toastTop"), L.ToastTop));
	L.FpsLeft = static_cast<float>(BRData::Num(J, TEXT("hud.fps.left"), L.FpsLeft));
	L.FpsTop = static_cast<float>(BRData::Num(J, TEXT("hud.fps.top"), L.FpsTop));
	Hud = SNew(SBRGameHud);
	Hud->SetLayout(L);
	Menu = SNew(SBRMenu, this);
	Menu->SetVisibility(EVisibility::Collapsed);
	GEngine->GameViewport->AddViewportWidgetContent(Menu.ToSharedRef(), 60);
	GEngine->GameViewport->AddViewportWidgetContent(Hud.ToSharedRef(), 70);   // toasts / FPS stay readable above the menu scrims
	bWidgetsAdded = true;
}

// ─── screen flow ────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGameFlowSubsystem::Open(EBRScreen NewScreen)
{
	Stack.Reset();
	Go(NewScreen);
}

void UBRGameFlowSubsystem::Push(EBRScreen NewScreen)
{
	if (Screen != EBRScreen::None) { Stack.Add(Screen); }
	Go(NewScreen);
}

void UBRGameFlowSubsystem::Back()
{
	if (Screen == EBRScreen::None) { return; }
	if (Stack.Num() > 0)
	{
		const EBRScreen Prev = Stack.Pop(EAllowShrinking::No);
		Go(Prev);
		return;
	}
	if (Screen == EBRScreen::Main) { return; }
	Go(EBRScreen::None);   // Pause / a screen opened over the game: resume
}

void UBRGameFlowSubsystem::Go(EBRScreen NewScreen)
{
	const EBRScreen Old = Screen;
	// W14 CORE: on a mission map the Main menu, the Campaign screen and a briefing belong to the menu map (Range_Main): travel
	// back there (loading screen) and open that screen (br.campaign.Travel 0: as before, here)
	if ((NewScreen == EBRScreen::Main || NewScreen == EBRScreen::Campaign || NewScreen == EBRScreen::Briefing) && UBRCampaignTravel::ShouldReturnToMenu(GetWorld()))
	{
		const UBRCampaignUi* Cu = UBRCampaignUi::Get(this);
		const FName Ms = NewScreen == EBRScreen::Briefing && Cu ? Cu->BriefingMission : NAME_None;
		UBRCampaignTravel* Tr = UBRCampaignTravel::Get(this);
		if (Tr && Tr->ReturnToMenu(GetWorld(), NewScreen, Ms))
		{
			UE_LOG(LogBRUI, Display, TEXT("BRUI screen %d routed to the menu map (%s)"), static_cast<int32>(NewScreen), *Ms.ToString());
			return;
		}
	}
	if (!bUiEnabled)
	{
		Screen = NewScreen;
		if (Old != Screen) { OnScreenChanged.Broadcast(Screen); }
		return;
	}
	EnsureWidgets();
	if (NewScreen == EBRScreen::None)
	{
		Stack.Reset();
		if (Old == EBRScreen::None) { return; }
		Screen = EBRScreen::None;
		bMainFlow = false;
		ApplyPause(Screen);
		LeaveFlyBy();
		SetInputForMenu(false);
		if (Menu.IsValid()) { Menu->SetVisibility(EVisibility::Collapsed); }
		OnScreenChanged.Broadcast(Screen);
		if (!bKeyHintShown)   // LEAD 2026-11-28: first time in play this session: how to reach the menu / swap weapons
		{
			bKeyHintShown = true;
			const UBRCampaignUi* Cu = UBRCampaignUi::Get(this);
			if (Cu && Cu->IsCampaignActive())   // W13 UI: in a campaign mission H does nothing and the verbal command matters
			{
				Toast(FText::FromString(TEXT("Esc  pause menu    F2  controls    Middle mouse / Y  verbal command    R  reload    1 2 3 4  guns")), 12.0f);
			}
			else
			{
				Toast(FText::FromString(TEXT("Esc  pause menu    F2  controls    1 2 3 4  guns    5  katana    F5  third person    R  reload    H  reset range")), 12.0f);
			}
		}
		return;
	}
	if (Old == EBRScreen::None)
	{
		bMainFlow = (NewScreen == EBRScreen::Main);
		if (Hud.IsValid()) { Hud->Lines.Reset(); Hud->Prompt.Reset(); Hud->Camp.bActive = false; Hud->Camp.bSub = false; }
		SetInputForMenu(true);
	}
	if (NewScreen == EBRScreen::Main && !bMainFlow)
	{
		bMainFlow = true;
	}
	Screen = NewScreen;
	if (bMainFlow) { EnterFlyBy(); }
	ApplyPause(Screen);
	if (Menu.IsValid())
	{
		Menu->SetVisibility(EVisibility::Visible);
		Menu->ShowScreen(Screen, true);
	}
	if (Hud.IsValid()) { Hud->Lines.Reset(); Hud->Prompt.Reset(); Hud->Camp.bActive = false; Hud->Camp.bSub = false; }
	OnScreenChanged.Broadcast(Screen);
}

void UBRGameFlowSubsystem::ShowResults(const FBRModeResult& Result)
{
	if (Result.ModeId == FName(TEXT("campaign")))
	{
		// W13 UI: the campaign never shows the Results screen; CORE's OnMissionEnded drives Debrief / MissionFailed. A stray
		// result (CORE calling NotifyFinished anyway) goes to the Campaign screen unless a mission end is already being shown.
		UE_LOG(LogBRUI, Display, TEXT("BRUI results for the campaign ignored (OnMissionEnded drives the debrief)"));
		TWeakObjectPtr<UBRGameFlowSubsystem> Weak = this;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float)
		{
			UBRGameFlowSubsystem* F = Weak.Get();
			UBRCampaignUi* Cu = F ? UBRCampaignUi::Get(F) : nullptr;
			if (F && Cu && F->GetScreen() == EBRScreen::None && !Cu->IsCampaignActive() && !Cu->IsEndPending())
			{
				Cu->bCampaignRoot = true;
				F->Open(EBRScreen::Campaign);
			}
			return false;
		}), 1.0f);
		return;
	}
	LastResult = Result;
	UE_LOG(LogBRUI, Display, TEXT("BRUI results: %s score=%.2f"), *Result.Title.ToString(), Result.Score);
	Open(EBRScreen::Results);
}

void UBRGameFlowSubsystem::OnModeFinished(const FBRModeResult& R) { ShowResults(R); }

const FBRModeResult& UBRGameFlowSubsystem::GetLastResult() const { return LastResult; }

void UBRGameFlowSubsystem::GoMainMenu()
{
	if (UBRCampaignTravel::ShouldReturnToMenu(GetWorld()))   // W14 CORE: the travel ends the mode (no Free Range restart here first)
	{
		Stack.Reset();
		Go(EBRScreen::Main);
		return;
	}
	if (UBRModeSubsystem* M = UBRModeSubsystem::Get(this)) { M->EndMode(false); }
	Stack.Reset();
	if (bUiEnabled)
	{
		if (Screen != EBRScreen::None) { bMainFlow = true; }
		Go(EBRScreen::Main);
	}
}

void UBRGameFlowSubsystem::QuitGame()
{
	UE_LOG(LogBRUI, Display, TEXT("BRUI quit"));
	if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(this)) { S->FlushSave(); }
	FPlatformMisc::RequestExit(false);
}

bool UBRGameFlowSubsystem::HandleMenuKey(const FKey& Key) { return Menu.IsValid() && Menu->HandleKey(Key); }

bool UBRGameFlowSubsystem::CanOpenPause() const
{
	if (!bUiEnabled || Screen != EBRScreen::None || UBRCampaignTravel::IsTravelling()) { return false; }
	const UBRCampaignTravel* Tr = UBRCampaignTravel::Get(this);
	if (Tr && Tr->IsBootMissionPending()) { return false; }
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	return PC && Cast<ABRWeaponCharacter>(PC->GetPawn()) != nullptr;
}

void UBRGameFlowSubsystem::Toast(const FText& Text, float Seconds)
{
	UE_LOG(LogBRUI, Display, TEXT("BRUI toast: %s"), *Text.ToString());
	if (!Hud.IsValid()) { return; }
	SBRGameHud::FToast T;
	T.Text = Text.ToString();
	T.Life = FMath::Max(0.5f, Seconds);
	Hud->Toasts.Add(T);
	if (Hud->Toasts.Num() > 4) { Hud->Toasts.RemoveAt(0); }
}

// ─── input mode / pause ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGameFlowSubsystem::SetInputForMenu(bool bMenu)
{
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (!PC) { return; }
	if (bMenu)
	{
		if (PC->MyHUD) { bHudWasShown = PC->MyHUD->bShowHUD; PC->MyHUD->bShowHUD = false; }   // the canvas HUD (crosshair, weapon panel) stays out of the menu
		// a held mouse button must not stay "down" in the character while the menu eats the release
		PC->FlushPressedKeys();
		PC->bShowMouseCursor = true;
		FInputModeUIOnly M;
		M.SetWidgetToFocus(Menu);
		M.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		PC->SetInputMode(M);
		if (FSlateApplication::IsInitialized() && Menu.IsValid()) { FSlateApplication::Get().SetKeyboardFocus(Menu, EFocusCause::SetDirectly); }
	}
	else
	{
		PC->bShowMouseCursor = false;
		PC->SetInputMode(FInputModeGameOnly());
		PC->FlushPressedKeys();
		// ADS / trigger are bound to key events; release them explicitly (the press may have been flushed away with the menu open)
		PC->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::RightMouseButton, IE_Released, 0.f));
		PC->InputKey(FInputKeyEventArgs::CreateSimulated(EKeys::LeftMouseButton, IE_Released, 0.f));
		if (PC->MyHUD) { PC->MyHUD->bShowHUD = bHudWasShown; }
		if (FSlateApplication::IsInitialized()) { FSlateApplication::Get().SetAllUserFocusToGameViewport(); }
	}
}

void UBRGameFlowSubsystem::ApplyPause(EBRScreen S)
{
	const bool bWant = S != EBRScreen::None && S != EBRScreen::Results && !bMainFlow && !bNoPause;
	if (bWant != bPausedByUs)
	{
		bPausedByUs = bWant;
		UGameplayStatics::SetGamePaused(this, bWant);
		UE_LOG(LogBRUI, Display, TEXT("BRUI game %s (screen %d)"), bWant ? TEXT("paused") : TEXT("resumed"), static_cast<int32>(S));
	}
}

// ─── fly-by camera ────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGameFlowSubsystem::EnterFlyBy()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (!PC || FlyCam.IsValid()) { return; }
	AActor* Pawn = PC->GetPawn();
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
	FlyOrigin = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
	const float Yaw = PC->GetControlRotation().Yaw;
	FlyFwd = FRotator(0.f, Yaw, 0.f).Vector();
	FActorSpawnParameters Sp;
	Sp.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ACameraActor* Cam = W->SpawnActor<ACameraActor>(FlyOrigin, FRotator(0.f, Yaw, 0.f), Sp);
	if (!Cam) { return; }
	double Fov = BRData::Num(J, TEXT("flyby.fov"), 52.0);
	if (const TSharedPtr<FJsonObject>& Pf = BRMap::Profile(W).Flyby) { Fov = BRData::Num(Pf, TEXT("fov"), Fov); }   // W14 CORE
	Cam->GetCameraComponent()->SetFieldOfView(static_cast<float>(Fov));
	Cam->GetCameraComponent()->bConstrainAspectRatio = false;
	FlyCam = Cam;
	FlyT = 0.f;
	UpdateFlyBy(0.f);
	PC->SetViewTargetWithBlend(Cam, 1.2f, VTBlend_Cubic, 2.f);
	if (Pawn && !Pawn->IsHidden()) { HiddenPawn = Pawn; Pawn->SetActorHiddenInGame(true); }   // no floating first-person gun in the shot
}

void UBRGameFlowSubsystem::LeaveFlyBy()
{
	APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (HiddenPawn.IsValid()) { HiddenPawn->SetActorHiddenInGame(false); HiddenPawn.Reset(); }
	if (!FlyCam.IsValid()) { return; }
	if (PC && PC->GetPawn()) { PC->SetViewTargetWithBlend(PC->GetPawn(), 0.9f, VTBlend_EaseInOut, 2.f); }
	TWeakObjectPtr<ACameraActor> Cam = FlyCam;
	FlyCam.Reset();
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Cam](float) { if (Cam.IsValid()) { Cam->Destroy(); } return false; }), 1.3f);
}

void UBRGameFlowSubsystem::UpdateFlyBy(float Dt)
{
	if (!FlyCam.IsValid()) { return; }
	FlyT += Dt;
	static float UiCenter = 3200.f, UiRadius = 3000.f, UiHeight = 330.f, UiLook = 7500.f, UiSpeed = 0.045f, UiSweep = 0.62f;
	static bool bCfg = false;
	if (!bCfg)
	{
		bCfg = true;
		const TSharedPtr<FJsonObject> C = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
		UiCenter = static_cast<float>(BRData::Num(C, TEXT("flyby.centerCm"), UiCenter));
		UiRadius = static_cast<float>(BRData::Num(C, TEXT("flyby.radiusCm"), UiRadius));
		UiHeight = static_cast<float>(BRData::Num(C, TEXT("flyby.heightCm"), UiHeight));
		UiLook = static_cast<float>(BRData::Num(C, TEXT("flyby.lookCm"), UiLook));
		UiSpeed = static_cast<float>(BRData::Num(C, TEXT("flyby.speed"), UiSpeed));
		UiSweep = static_cast<float>(BRData::Num(C, TEXT("flyby.sweepRad"), UiSweep));
	}
	// W14 CORE: the map profile's "flyby" ({"centerCm", "radiusCm", "heightCm", "lookCm", "speed", "sweepRad", "fov"}) over ui.json
	float Center = UiCenter, Radius = UiRadius, Height = UiHeight, Look = UiLook, Speed = UiSpeed, Sweep = UiSweep;
	if (const TSharedPtr<FJsonObject>& Pf = BRMap::Profile(GetWorld()).Flyby)
	{
		Center = static_cast<float>(BRData::Num(Pf, TEXT("centerCm"), Center));
		Radius = static_cast<float>(BRData::Num(Pf, TEXT("radiusCm"), Radius));
		Height = static_cast<float>(BRData::Num(Pf, TEXT("heightCm"), Height));
		Look = static_cast<float>(BRData::Num(Pf, TEXT("lookCm"), Look));
		Speed = static_cast<float>(BRData::Num(Pf, TEXT("speed"), Speed));
		Sweep = static_cast<float>(BRData::Num(Pf, TEXT("sweepRad"), Sweep));
	}
	const FVector Right = FVector::CrossProduct(FVector::UpVector, FlyFwd);
	const float Phi = Sweep * FMath::Sin(FlyT * Speed * UE_TWO_PI);
	const FVector C = FlyOrigin + FlyFwd * Center;
	const FVector Pos = C + (-FlyFwd * FMath::Cos(Phi) + Right * FMath::Sin(Phi)) * Radius + FVector(0.f, 0.f, Height + 70.f * FMath::Sin(FlyT * 0.31f));
	const FVector Tgt = FlyOrigin + FlyFwd * Look + Right * (260.f * FMath::Sin(FlyT * 0.13f)) + FVector(0.f, 0.f, 150.f);
	FlyCam->SetActorLocationAndRotation(Pos, (Tgt - Pos).Rotation());
}

// ─── per-frame ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRGameFlowSubsystem::Tick(float DeltaTime)
{
	if (!bUiEnabled) { return; }
	const double T0 = FPlatformTime::Seconds();
	if (!bAutoOpened)
	{
		APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr;
		UBRCampaignTravel* Tr = UBRCampaignTravel::Get(this);
		// Scene placement needs world time to advance. Opening a pausing menu or playing its
		// briefing before travel finishes can strand the load until the readiness timeout.
		if (PC && PC->GetPawn() && ++WaitFrames > 6 && !UBRCampaignTravel::IsTravelling() && !(Tr && Tr->IsBootMissionPending()))
		{
			bAutoOpened = true;
			if (Cast<ABRWeaponCharacter>(PC->GetPawn()))
			{
				EBRScreen Start = EBRScreen::Main;
				if (!StartScreenName.IsEmpty())
				{
					const UEnum* En = StaticEnum<EBRScreen>();
					const int64 V = En ? En->GetValueByNameString(StartScreenName) : INDEX_NONE;
					if (V != INDEX_NONE) { Start = static_cast<EBRScreen>(V); }
					else if (StartScreenName.Equals(TEXT("none"), ESearchCase::IgnoreCase)) { Start = EBRScreen::None; }
				}
				// W14 CORE: back on the menu map after a mission: the screen asked for (Campaign root, a briefing, Main); a mission
				// map (or a mission arriving through the loading screen) opens no menu
				EBRScreen Ret = EBRScreen::None;
				FName RetMission;
				const UBRCampaignSubsystem* Campaign = UBRCampaignSubsystem::Get(this);
				if (Tr && Tr->TakeReturnScreen(GetWorld(), Ret, RetMission))
				{
					Start = EBRScreen::None;
					UBRCampaignUi* Cu = UBRCampaignUi::Get(this);
					if (Ret == EBRScreen::Campaign || Ret == EBRScreen::Briefing)
					{
						// Restore the same fly-by and Back stack as Main -> Campaign -> Briefing.
						if (Cu) { Cu->bCampaignRoot = false; }
						Open(EBRScreen::Main);
						Push(EBRScreen::Campaign);
						if (Ret == EBRScreen::Briefing && Cu && !RetMission.IsNone())
						{
							Cu->BriefingMission = RetMission;
							Push(EBRScreen::Briefing);
						}
					}
					else if (Ret != EBRScreen::None)
					{
						Open(Ret);
					}
				}
				else if ((UBRCampaignTravel::Enabled() && !BRMap::Profile(GetWorld()).IsLegacy()) ||
				         (Campaign && !Campaign->GetActiveMission().IsNone()))
				{
					if (Start != EBRScreen::None) { UE_LOG(LogBRUI, Display, TEXT("BRUI no start screen on %s (a mission map / a mission arriving)"), *BRMap::ShortName(GetWorld())); }
					Start = EBRScreen::None;
				}
				if (Start != EBRScreen::None) { Open(Start); }
			}
		}
	}
	if (bMainFlow) { UpdateFlyBy(DeltaTime); }
	UpdateHud(DeltaTime);
	LastTickMs = (FPlatformTime::Seconds() - T0) * 1000.0;
}

void UBRGameFlowSubsystem::UpdateHud(float Dt)
{
	if (!Hud.IsValid()) { return; }
	const double RealDt = FMath::Max(1e-4, static_cast<double>(FApp::GetDeltaTime()));
	Fps = FMath::Lerp(Fps, static_cast<float>(1.0 / RealDt), 0.06f);
	Hud->FpsValue = Fps;
	Hud->FrameMs = 1000.f / FMath::Max(1.f, Fps);
	if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(this)) { Hud->bShowFps = S->GetSettings().bShowFps; }
	if (UBRCampaignUi* Cu = UBRCampaignUi::Get(this)) { Cu->TickUi(static_cast<float>(RealDt), this, Hud.Get()); }   // W13 UI: campaign HUD feed + mission-end hand-off
	if (Screen != EBRScreen::None) { return; }
	UBRModeSubsystem* M = UBRModeSubsystem::Get(this);
	if (!M) { return; }
	M->GetHudLines(Hud->Lines);
	Hud->Prompt = M->GetCenterPrompt().ToString();
	if (bDemo && Hud->Lines.Num() == 0 && !Hud->Camp.bActive)   // W13 UI: no placeholder drill panel lines under a campaign mission
	{
		// -BRMenuTest only: placeholder mode panel while MODES is still a stub (screenshots of the overlay layout)
		auto L = [](const TCHAR* A, const TCHAR* B, bool bBig = false, FLinearColor C = FLinearColor::White) { FBRHudLine X; X.Label = FText::FromString(A); X.Value = FText::FromString(B); X.bBig = bBig; X.Color = C; return X; };
		Hud->Lines = {L(TEXT("Time"), TEXT("12.48 s"), true), L(TEXT("Hits"), TEXT("6 / 8")), L(TEXT("Accuracy"), TEXT("75 %")), L(TEXT("Par"), TEXT("1.80 s")), L(TEXT("Last split"), TEXT("0.21 s"), false, FLinearColor(0.46f, 0.8f, 0.52f))};
		Hud->ModeName = TEXT("Pistol Drills");
		Hud->Prompt = DemoPrompt;
		return;
	}
	static FName LastMode;
	if (M->GetActiveMode() == FName(TEXT("campaign")))   // W13 UI: the HUD names the mission, not the mode
	{
		LastMode = M->GetActiveMode();
		if (const UBRCampaignSubsystem* Cs = UBRCampaignSubsystem::Get(this)) { Hud->ModeName = Cs->GetMissionTitle().ToString(); }
	}
	else if (M->GetActiveMode() != LastMode || Hud->ModeName.IsEmpty())
	{
		LastMode = M->GetActiveMode();
		Hud->ModeName.Reset();
		for (const FBRModeInfo& I : M->GetModes()) { if (I.Id == LastMode && !LastMode.IsNone()) { Hud->ModeName = I.Name.ToString(); } }
	}
}

FString UBRGameFlowSubsystem::DebugState() const
{
	return FString::Printf(TEXT("screen=%d stack=%d mainFlow=%d paused=%d ui=%d demo=%d flyCam=%d hudLines=%d tickMs=%.3f paintMs=%.3f"), static_cast<int32>(Screen), Stack.Num(), bMainFlow,
	                       bPausedByUs, bUiEnabled, bDemo, FlyCam.IsValid(), Hud.IsValid() ? Hud->Lines.Num() : -1, LastTickMs, Hud.IsValid() ? Hud->LastPaintMs : -1.0);
}

void UBRGameFlowSubsystem::TestPause(float RealSeconds)
{
	UWorld* W = GetWorld();
	if (!W) { return; }
	const double T0 = W->GetTimeSeconds();
	const double D0 = W->GetDeltaSeconds();
	UGameplayStatics::SetGamePaused(this, true);
	UE_LOG(LogBRUI, Display, TEXT("BRUI pausetest: paused at world time %.3f"), T0);
	TWeakObjectPtr<UBRGameFlowSubsystem> Weak = this;
	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, T0, D0](float)
	{
		UBRGameFlowSubsystem* S = Weak.Get();
		if (!S || !S->GetWorld()) { return false; }
		UE_LOG(LogBRUI, Display, TEXT("BRUI pausetest: still paused, world time %.3f (advanced %.4f s, expect 0) paused=%d"), S->GetWorld()->GetTimeSeconds(), S->GetWorld()->GetTimeSeconds() - T0, UGameplayStatics::IsGamePaused(S));
		UGameplayStatics::SetGamePaused(S, false);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak, T0](float)
		{
			if (UBRGameFlowSubsystem* S2 = Weak.Get()) { UE_LOG(LogBRUI, Display, TEXT("BRUI pausetest: resumed, world time %.3f paused=%d"), S2->GetWorld()->GetTimeSeconds(), UGameplayStatics::IsGamePaused(S2)); }
			return false;
		}), 0.5f);
		return false;
	}), RealSeconds);
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
UBRGameFlowSubsystem* Flow(UWorld* W) { return W ? W->GetSubsystem<UBRGameFlowSubsystem>() : nullptr; }
bool NeedUi(UBRGameFlowSubsystem* F)
{
	if (!F || !F->IsUiEnabled()) { UE_LOG(LogBRUI, Display, TEXT("BRUI: UI disabled in this run (automation); start with -BRMenuTest or -BRMenu=<screen>")); return false; }
	return true;
}

FAutoConsoleCommandWithWorldAndArgs GUiOpen(TEXT("br.ui.Open"), TEXT("br.ui.Open <Main|Modes|Loadout|Humans|Settings|Controls|Pause|Results|Campaign|Briefing|Debrief|MissionFailed|Codex|Ending|None>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRGameFlowSubsystem* F = Flow(W);
		if (!NeedUi(F) || A.Num() < 1) { return; }
		const UEnum* En = StaticEnum<EBRScreen>();
		const int64 V = En ? En->GetValueByNameString(A[0]) : INDEX_NONE;
		if (V == INDEX_NONE) { UE_LOG(LogBRUI, Display, TEXT("BRUI: unknown screen %s"), *A[0]); return; }
		F->Open(static_cast<EBRScreen>(V));
	}));
FAutoConsoleCommandWithWorldAndArgs GUiKey(TEXT("br.ui.Key"), TEXT("br.ui.Key <Up|Down|Left|Right|Enter|Escape|Tab|...>: sends a key to the open menu (or Esc while playing)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRGameFlowSubsystem* F = Flow(W);
		if (!NeedUi(F) || A.Num() < 1) { return; }
		const FKey K(*A[0]);
		if (!K.IsValid()) { UE_LOG(LogBRUI, Display, TEXT("BRUI: unknown key %s"), *A[0]); return; }
		if (F->IsMenuOpen()) { F->HandleMenuKey(K); }
		else if (K == EKeys::Escape && F->CanOpenPause()) { F->Open(EBRScreen::Pause); }
		UE_LOG(LogBRUI, Display, TEXT("BRUI key %s -> %s"), *A[0], *F->DebugState());
	}));
FAutoConsoleCommandWithWorldAndArgs GUiClick(TEXT("br.ui.Click"), TEXT("br.ui.Click <row index>: activates a row of the open screen (see br.ui.Dump)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRGameFlowSubsystem* F = Flow(W);
		if (!NeedUi(F) || A.Num() < 1 || !F->GetMenu()) { return; }
		F->GetMenu()->ClickRow(FCString::Atoi(*A[0]));
	}));
FAutoConsoleCommandWithWorldAndArgs GUiDump(TEXT("br.ui.Dump"), TEXT("Logs the open screen, its rows and the focus"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		UBRGameFlowSubsystem* F = Flow(W);
		if (!F) { return; }
		UE_LOG(LogBRUI, Display, TEXT("BRUI %s\n%s"), *F->DebugState(), F->GetMenu() ? *F->GetMenu()->Dump() : TEXT(""));
	}));
FAutoConsoleCommandWithWorldAndArgs GUiToast(TEXT("br.ui.Toast"), TEXT("br.ui.Toast <text>"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRGameFlowSubsystem* F = Flow(W)) { F->Toast(FText::FromString(FString::Join(A, TEXT(" "))), 3.f); }
	}));
FAutoConsoleCommandWithWorldAndArgs GUiPauseTest(TEXT("br.ui.PauseTest"), TEXT("br.ui.PauseTest [real seconds]: pauses the world, logs that world time stands still, resumes"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRGameFlowSubsystem* F = Flow(W)) { F->TestPause(A.Num() ? FCString::Atof(*A[0]) : 2.f); }
	}));
FAutoConsoleCommandWithWorldAndArgs GUiPrompt(TEXT("br.ui.Prompt"), TEXT("br.ui.Prompt <text>: demo centre prompt (-BRMenuTest only)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRGameFlowSubsystem* F = Flow(W)) { F->SetDemoPrompt(FString::Join(A, TEXT(" "))); }
	}));
FAutoConsoleCommandWithWorldAndArgs GUiNoPause(TEXT("br.ui.NoPause"), TEXT("br.ui.NoPause 0|1: menus do not pause the world (so BRScript timers keep running in screenshot tests)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRGameFlowSubsystem* F = Flow(W)) { F->SetNoPause(A.Num() == 0 || FCString::Atoi(*A[0]) != 0); }
	}));
FAutoConsoleCommandWithWorldAndArgs GUiShot(TEXT("br.ui.RealShot"), TEXT("br.ui.RealShot <png> [real seconds]: screenshot after a real-time delay (works while the world is paused)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld*)
	{
		if (A.Num() < 1) { return; }
		const FString Path = A[0];
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Path](float) { FScreenshotRequest::RequestScreenshot(Path, true, false); UE_LOG(LogBRUI, Display, TEXT("BRUI shot %s"), *Path); return false; }),
		                                     A.Num() > 1 ? FCString::Atof(*A[1]) : 0.6f);
	}));
FAutoConsoleCommandWithWorldAndArgs GUiQuit(TEXT("br.ui.Quit"), TEXT("br.ui.Quit [real seconds]: exits the game after a real-time delay"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld*)
	{
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float) { FPlatformMisc::RequestExit(false); return false; }), A.Num() ? FCString::Atof(*A[0]) : 0.f);
	}));
FAutoConsoleCommandWithWorldAndArgs GUiStatus(TEXT("br.ui.Status"), TEXT("Logs the flow state, the HUD paint cost and the settings"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W)
	{
		if (UBRGameFlowSubsystem* F = Flow(W))
		{
			const FBRSettings S = UBRSettingsSubsystem::Get(F)->GetSettings();
			UE_LOG(LogBRUI, Display, TEXT("BRUI %s | settings: sens %.2f ads %.2f invY %d fov %.0f quality %d fps %d metric %d master %.2f fx %.2f gore %d subtitles %d voice %.2f automation=%d"), *F->DebugState(), S.MouseSensitivity,
			       S.AdsSensitivity, S.bInvertY, S.FovDeg, S.Quality, S.bShowFps, S.bMetricUnits, S.MasterVolume, S.EffectsVolume, S.GoreLevel, S.bSubtitles, S.VoiceVolume, UBRSettingsSubsystem::IsAutomationRun());
		}
	}));
FAutoConsoleCommandWithWorldAndArgs GUiSet(TEXT("br.ui.Set"), TEXT("br.ui.Set <field> <value>: mouse ads invertY fov quality fps shotcard metric master fx gore subtitles voice (settings test hook)"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(W);
		if (!St || A.Num() < 2) { return; }
		FBRSettings S = St->GetSettings();
		const float V = FCString::Atof(*A[1]);
		const FString K = A[0].ToLower();
		if (K == TEXT("mouse")) { S.MouseSensitivity = V; } else if (K == TEXT("ads")) { S.AdsSensitivity = V; } else if (K == TEXT("inverty")) { S.bInvertY = V != 0.f; }
		else if (K == TEXT("fov")) { S.FovDeg = V; } else if (K == TEXT("quality")) { S.Quality = static_cast<int32>(V); } else if (K == TEXT("fps")) { S.bShowFps = V != 0.f; }
		else if (K == TEXT("shotcard")) { S.bShowShotCard = V != 0.f; } else if (K == TEXT("metric")) { S.bMetricUnits = V != 0.f; } else if (K == TEXT("master")) { S.MasterVolume = V; }
		else if (K == TEXT("fx")) { S.EffectsVolume = V; } else if (K == TEXT("gore")) { S.GoreLevel = static_cast<int32>(V); }
		else if (K == TEXT("subtitles")) { S.bSubtitles = V != 0.f; } else if (K == TEXT("voice")) { S.VoiceVolume = V; }
		St->SetSettings(S);
	}));
}

// ─── UBRSettingsSubsystem ────────────────────────────────────────────────────────────────────────────────────────────────
UBRSettingsSubsystem* UBRSettingsSubsystem::Get(const UObject* WorldContext)
{
	const UGameInstance* GI = UGameplayStatics::GetGameInstance(WorldContext);
	return GI ? GI->GetSubsystem<UBRSettingsSubsystem>() : nullptr;
}

namespace
{
FString SettingsPath() { return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("settings.json")); }
}

void UBRSettingsSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	bAutomation = IsAutomationRun() && !(CmdHas(TEXT("BRMenuTest")) && CmdHas(TEXT("BRMenuSettings")));
	AppliedQuality = -1;
	if (!bAutomation) { Load(); }
}

void UBRSettingsSubsystem::Deinitialize()
{
	if (bDirty) { FlushSave(); }
	FTSTicker::GetCoreTicker().RemoveTicker(SaveTicker);
	Super::Deinitialize();
}

void UBRSettingsSubsystem::Load()
{
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(SettingsPath());
	if (!J.IsValid()) { return; }
	FBRSettings D;
	Settings.MouseSensitivity = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("mouseSensitivity"), D.MouseSensitivity)), 0.1f, 5.f);
	Settings.AdsSensitivity = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("adsSensitivity"), D.AdsSensitivity)), 0.1f, 3.f);
	Settings.bInvertY = BRData::Bool(J, TEXT("invertY"), D.bInvertY);
	Settings.FovDeg = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("fovDeg"), D.FovDeg)), 60.f, 120.f);
	Settings.Quality = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("quality"), D.Quality)), -1, 4);
	Settings.bShowShotCard = BRData::Bool(J, TEXT("showShotCard"), D.bShowShotCard);
	Settings.bShowFps = BRData::Bool(J, TEXT("showFps"), D.bShowFps);
	Settings.bMetricUnits = BRData::Bool(J, TEXT("metricUnits"), D.bMetricUnits);
	Settings.MasterVolume = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("masterVolume"), D.MasterVolume)), 0.f, 1.f);
	Settings.EffectsVolume = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("effectsVolume"), D.EffectsVolume)), 0.f, 1.f);
	Settings.GoreLevel = FMath::Clamp(static_cast<int32>(BRData::Num(J, TEXT("goreLevel"), D.GoreLevel)), 0, 2);
	Settings.bSubtitles = BRData::Bool(J, TEXT("subtitles"), D.bSubtitles);   // W13 UI
	Settings.VoiceVolume = FMath::Clamp(static_cast<float>(BRData::Num(J, TEXT("voiceVolume"), D.VoiceVolume)), 0.f, 1.f);
	Display.ResX = static_cast<int32>(BRData::Num(J, TEXT("display.resX"), 0));
	Display.ResY = static_cast<int32>(BRData::Num(J, TEXT("display.resY"), 0));
	Display.WindowMode = static_cast<int32>(BRData::Num(J, TEXT("display.windowMode"), -1));
	Display.VSync = static_cast<int32>(BRData::Num(J, TEXT("display.vsync"), -1));
}

void UBRSettingsSubsystem::FlushSave()
{
	bDirty = false;
	if (bAutomation) { return; }
	TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetNumberField(TEXT("mouseSensitivity"), Settings.MouseSensitivity);
	J->SetNumberField(TEXT("adsSensitivity"), Settings.AdsSensitivity);
	J->SetBoolField(TEXT("invertY"), Settings.bInvertY);
	J->SetNumberField(TEXT("fovDeg"), Settings.FovDeg);
	J->SetNumberField(TEXT("quality"), Settings.Quality);
	J->SetBoolField(TEXT("showShotCard"), Settings.bShowShotCard);
	J->SetBoolField(TEXT("showFps"), Settings.bShowFps);
	J->SetBoolField(TEXT("metricUnits"), Settings.bMetricUnits);
	J->SetNumberField(TEXT("masterVolume"), Settings.MasterVolume);
	J->SetNumberField(TEXT("effectsVolume"), Settings.EffectsVolume);
	J->SetNumberField(TEXT("goreLevel"), Settings.GoreLevel);
	J->SetBoolField(TEXT("subtitles"), Settings.bSubtitles);   // W13 UI
	J->SetNumberField(TEXT("voiceVolume"), Settings.VoiceVolume);
	TSharedRef<FJsonObject> D = MakeShared<FJsonObject>();
	D->SetNumberField(TEXT("resX"), Display.ResX);
	D->SetNumberField(TEXT("resY"), Display.ResY);
	D->SetNumberField(TEXT("windowMode"), Display.WindowMode);
	D->SetNumberField(TEXT("vsync"), Display.VSync);
	J->SetObjectField(TEXT("display"), D);
	FString Out;
	const TSharedRef<TJsonWriter<>> Wr = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(J, Wr);
	FFileHelper::SaveStringToFile(Out, *SettingsPath());
	UE_LOG(LogBRUI, Display, TEXT("BRUI settings saved: %s"), *SettingsPath());
}

void UBRSettingsSubsystem::ScheduleSave()
{
	bDirty = true;
	if (SaveTicker.IsValid()) { return; }
	SaveTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float)
	{
		SaveTicker.Reset();
		if (bDirty) { FlushSave(); }
		return false;
	}), 0.6f);
}

void UBRSettingsSubsystem::SetSettings(const FBRSettings& N)
{
	Settings = N;
	Settings.MouseSensitivity = FMath::Clamp(Settings.MouseSensitivity, 0.1f, 5.f);
	Settings.AdsSensitivity = FMath::Clamp(Settings.AdsSensitivity, 0.1f, 3.f);
	Settings.FovDeg = FMath::Clamp(Settings.FovDeg, 60.f, 120.f);
	Settings.Quality = FMath::Clamp(Settings.Quality, -1, 4);
	Settings.MasterVolume = FMath::Clamp(Settings.MasterVolume, 0.f, 1.f);
	Settings.EffectsVolume = FMath::Clamp(Settings.EffectsVolume, 0.f, 1.f);
	Settings.GoreLevel = FMath::Clamp(Settings.GoreLevel, 0, 2);
	Settings.VoiceVolume = FMath::Clamp(Settings.VoiceVolume, 0.f, 1.f);
	if (!bAutomation)
	{
		ScheduleSave();
		const UGameInstance* GI = GetGameInstance();
		ApplyToWorld(GI ? GI->GetWorld() : nullptr);
	}
	OnSettingsChanged.Broadcast();
}

void UBRSettingsSubsystem::ResetToDefaults()
{
	SetSettings(FBRSettings());
}

void UBRSettingsSubsystem::ApplyToWorld(UWorld* World)
{
	if (bAutomation) { return; }
	ApplyAudio();
	// quality: -1 = the perf governor decides (adaptive); 1..4 pins every managed sg.* group at that level through the governor
	// W14 CORE: a pinned quality is re-applied in every world (a campaign map travel brings a new governor; adaptive needs nothing)
	static TWeakObjectPtr<UWorld> QualityWorld;
	if (World && (Settings.Quality != AppliedQuality || (Settings.Quality >= 0 && QualityWorld.Get() != World)))
	{
		QualityWorld = World;
		if (UBRPerfGovernor* G = UBRPerfGovernor::Get(World))
		{
			if (Settings.Quality < 0) { G->Force(0); G->SetEnabled(true); }
			else { G->Force(Settings.Quality); }
			UE_LOG(LogBRUI, Display, TEXT("BRUI quality %d -> governor %s"), Settings.Quality, *G->ShortStatus());
			AppliedQuality = Settings.Quality;
		}
	}
}

void UBRSettingsSubsystem::ApplyAudio()
{
	if (!GEngine) { return; }
	FAudioDeviceHandle AD = GEngine->GetMainAudioDevice();
	if (!AD.IsValid()) { return; }
	AD->SetTransientPrimaryVolume(Settings.MasterVolume);
	// effects: the engine Master sound class through a transient mix override (every game sound is in it; the master slider scales the device)
	static TStrongObjectPtr<USoundMix> Mix;
	static TWeakObjectPtr<USoundClass> Cls;
	if (!Mix.IsValid()) { Mix.Reset(NewObject<USoundMix>(GetTransientPackage(), TEXT("BRUI_EffectsMix"))); }
	if (!Cls.IsValid()) { Cls = LoadObject<USoundClass>(nullptr, TEXT("/Engine/EngineSounds/Master.Master")); }
	if (Mix.IsValid() && Cls.IsValid())
	{
		AD->PushSoundMixModifier(Mix.Get());
		AD->SetSoundMixClassOverride(Mix.Get(), Cls.Get(), Settings.EffectsVolume, 1.f, 0.05f, true);
	}
	// W13 UI: FBRSettings::VoiceVolume (Settings "Voice and radio volume") is applied by VOICE itself (UBRCampaignDialogue: its
	// sound class + mix override, polled each tick; board 19:14), so nothing is pushed here.
}

void UBRSettingsSubsystem::SetDisplay(const FDisplayPrefs& P)
{
	Display = P;
	if (!bAutomation) { ScheduleSave(); }
	UGameUserSettings* Gus = GEngine ? GEngine->GetGameUserSettings() : nullptr;
	if (!Gus || bAutomation) { return; }
	if (P.ResX > 0 && P.ResY > 0) { Gus->SetScreenResolution(FIntPoint(P.ResX, P.ResY)); }
	if (P.WindowMode >= 0) { Gus->SetFullscreenMode(static_cast<EWindowMode::Type>(FMath::Clamp(P.WindowMode, 0, 2))); }
	if (P.VSync >= 0)
	{
		if (IConsoleVariable* V = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync"))) { V->Set(P.VSync, ECVF_SetByGameSetting); }
	}
	Gus->ApplyResolutionSettings(false);   // resolution + window mode only: ApplySettings would also push the saved scalability levels over the perf governor's
	UE_LOG(LogBRUI, Display, TEXT("BRUI display %dx%d mode %d vsync %d"), P.ResX, P.ResY, P.WindowMode, P.VSync);
}

void UBRSettingsSubsystem::ApplyDisplayAtStart()
{
	static bool bDone = false;
	if (bDone || bAutomation) { return; }
	bDone = true;
	if (HasValue(TEXT("ResX=")) || HasValue(TEXT("ResY=")) || CmdHas(TEXT("windowed")) || CmdHas(TEXT("fullscreen")) || CmdHas(TEXT("ForceRes")))
	{
		return;   // the launcher picked the window: leave it
	}
	if (Display.ResX > 0 || Display.WindowMode >= 0 || Display.VSync >= 0) { SetDisplay(Display); }
}
