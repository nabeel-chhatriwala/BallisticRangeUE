#include "Ask/BRAskSubsystem.h"
#include "UI/BRGameFlowSubsystem.h"

#include "Ask/SBRAskChat.h"
#include "Containers/Ticker.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Console.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/CoreMisc.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/OutputDevice.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Script/BRScriptSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Widgets/SViewport.h"

DEFINE_LOG_CATEGORY(LogBRAsk);

// ─── log capture: data / script warnings + errors -> chat + request context ────────────────────────────────────────
class FBRAskLogCapture : public FOutputDevice
{
public:
	virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
	{
		static const FName Data(TEXT("LogBRData"));
		const ELogVerbosity::Type Vb = static_cast<ELogVerbosity::Type>(Verbosity & ELogVerbosity::VerbosityMask);
		if (Category != Data || Vb > ELogVerbosity::Warning || Vb == ELogVerbosity::NoLogging)
		{
			return;
		}
		const FString Msg(V);
		if (Msg.Contains(TEXT("redefined")) && Msg.Contains(TEXT("zz_ask")))
		{
			return;   // an intentional override in a zz_ask file
		}
		FScopeLock Lock(&Cs);
		if (Pending.Num() < 50)
		{
			Pending.Add(FString::Printf(TEXT("%s: %s"), Vb <= ELogVerbosity::Error ? TEXT("data error") : TEXT("data warning"), V));
		}
	}
	virtual bool CanBeUsedOnAnyThread() const override { return true; }
	virtual bool CanBeUsedOnMultipleThreads() const override { return true; }
	void Take(TArray<FString>& Out)
	{
		FScopeLock Lock(&Cs);
		Out = MoveTemp(Pending);
		Pending.Reset();
	}

private:
	FCriticalSection Cs;
	TArray<FString> Pending;
};

// ─── input: open key, Esc, swallow mouse while typing ───────────────────────────────────────────────────────────────
class FBRAskInput : public IInputProcessor
{
public:
	TWeakObjectPtr<UBRAskSubsystem> Owner;

	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}

	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& E) override
	{
		UBRAskSubsystem* O = Owner.Get();
		if (!O)
		{
			return false;
		}
		if (O->IsChatOpen())
		{
			if (E.GetKey() == EKeys::F6)
			{
				if (!E.IsRepeat())
				{
					const int32 N = UE_ARRAY_COUNT(BRChatModels);
					O->SelectModel((O->ModelIndex() + (E.IsShiftDown() ? N - 1 : 1)) % N);
				}
				return true;
			}
			if (E.GetKey() == EKeys::Escape)
			{
				O->CloseChat();
				return true;
			}
			return false;
		}
		if (!O->IsOpenChord(E) || !GEngine || !GEngine->GameViewport)
		{
			return false;
		}
		if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(O))
		{
			if (Flow->IsMenuOpen()) { return false; }   // UI agent (wave 6): the game menu owns the keyboard (the chat would reset the input mode on close)
		}
		if (GEngine->GameViewport->ViewportConsole && GEngine->GameViewport->ViewportConsole->ConsoleActive())
		{
			return false;   // the UE console (`) is open: Enter belongs to it
		}
		const TSharedPtr<SWidget> Focus = SlateApp.GetKeyboardFocusedWidget();
		const TSharedPtr<SViewport> Vp = GEngine->GameViewport->GetGameViewportWidget();
		if (Focus.IsValid() && Focus != Vp)
		{
			return false;   // some other UI has the keyboard
		}
		O->OpenChat();
		return true;
	}

	// While the chat is open the game must not see the mouse (the viewport would take keyboard focus back on a click),
	// but the text box must: clicks on it go through (caret / selection), clicks anywhere else just refocus it.
	bool Swallow() const
	{
		const UBRAskSubsystem* O = Owner.Get();
		return O && O->IsChatOpen();
	}
	bool OverInput(const FPointerEvent& E) const
	{
		const UBRAskSubsystem* O = Owner.Get();
		return O && O->IsOverChatInput(E.GetScreenSpacePosition());
	}
	virtual bool HandleMouseButtonDownEvent(FSlateApplication&, const FPointerEvent& E) override
	{
		if (!Swallow() || OverInput(E))
		{
			return false;
		}
		Owner->FocusChatInput();
		return true;
	}
	virtual bool HandleMouseButtonUpEvent(FSlateApplication&, const FPointerEvent& E) override { return Swallow() && !OverInput(E) && !IsLeftDrag(E); }
	virtual bool HandleMouseButtonDoubleClickEvent(FSlateApplication&, const FPointerEvent& E) override { return Swallow() && !OverInput(E); }
	virtual bool HandleMouseWheelOrGestureEvent(FSlateApplication&, const FPointerEvent&, const FPointerEvent*) override { return Swallow(); }
	virtual bool HandleMouseMoveEvent(FSlateApplication&, const FPointerEvent& E) override { return Swallow() && !OverInput(E) && !IsLeftDrag(E); }
	/** A selection drag that started in the text box keeps getting moves / the release even outside it. */
	static bool IsLeftDrag(const FPointerEvent& E)
	{
		return E.IsMouseButtonDown(EKeys::LeftMouseButton) || E.GetEffectingButton() == EKeys::LeftMouseButton;
	}
	virtual const TCHAR* GetDebugName() const override { return TEXT("BRAskInput"); }
};

namespace
{
	FString GSessionId;
	int32 GAskModelIndex = 0;   // shared across map travel, reset when the game exits
	int32 GRequestSerial = 0;

	FString NewSessionId()
	{
		return FGuid::NewGuid().ToString(EGuidFormats::DigitsWithHyphensLower);
	}

	FString JsonToString(const TSharedPtr<FJsonObject>& O)
	{
		FString Out;
		const TSharedRef<TJsonWriter<>> W = TJsonWriterFactory<>::Create(&Out);
		FJsonSerializer::Serialize(O.ToSharedRef(), W);
		return Out;
	}

	TArray<TSharedPtr<FJsonValue>> VecJson(const FVector& V)
	{
		return {MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.X)), MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.Y)),
		        MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.Z))};
	}

	TArray<TSharedPtr<FJsonValue>> DirJson(const FVector& V)
	{
		return {MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.X * 1000.0) / 1000.0), MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.Y * 1000.0) / 1000.0),
		        MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V.Z * 1000.0) / 1000.0)};
	}

	FString AskTagValue(const AActor* A, const TCHAR* Prefix)
	{
		for (const FName& T : A->Tags)
		{
			FString S = T.ToString();
			if (S.RemoveFromStart(Prefix))
			{
				return S;
			}
		}
		return FString();
	}

	/** Reads a file another process (the WSL bridge) may be writing at the same time. */
	bool ReadShared(const FString& Path, FString& Out)
	{
		return FFileHelper::LoadFileToString(Out, *Path, FFileHelper::EHashOptions::None, FILEREAD_Silent | FILEREAD_AllowWrite);
	}

	TSharedPtr<FJsonObject> ReadSharedJson(const FString& Path)
	{
		FString Text;
		TSharedPtr<FJsonObject> J;
		if (ReadShared(Path, Text))
		{
			const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
			FJsonSerializer::Deserialize(R, J);
		}
		return J;
	}

	bool WriteAtomic(const FString& Path, const FString& Text)
	{
		const FString Tmp = Path + TEXT(".tmp");
		if (!FFileHelper::SaveStringToFile(Text, *Tmp, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			return false;
		}
		return IFileManager::Get().Move(*Path, *Tmp, true, true);
	}
}

// ─── lifecycle ──────────────────────────────────────────────────────────────────────────────────────────────────────
UBRAskSubsystem* UBRAskSubsystem::Get(const UObject* WorldContext)
{
	UWorld* W = WorldContext ? WorldContext->GetWorld() : nullptr;
	return W ? W->GetSubsystem<UBRAskSubsystem>() : nullptr;
}

void UBRAskSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	ReadConfig();
	if (GSessionId.IsEmpty())
	{
		GSessionId = NewSessionId();
	}
	IFileManager::Get().MakeDirectory(*AskDir(), true);
	LogCapture = MakeShared<FBRAskLogCapture>();
	GLog->AddOutputDevice(LogCapture.Get());
	if (FSlateApplication::IsInitialized())
	{
		Input = MakeShared<FBRAskInput>();
		Input->Owner = this;
		FSlateApplication::Get().RegisterInputPreProcessor(Input);
	}
	UE_LOG(LogBRAsk, Log, TEXT("ask: session %s, requests in %s"), *GSessionId, *AskDir());
}

void UBRAskSubsystem::Deinitialize()
{
	if (Input.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(Input);
	}
	Input.Reset();
	if (LogCapture)
	{
		GLog->RemoveOutputDevice(LogCapture.Get());
		LogCapture.Reset();
	}
	RemoveUi();
	Super::Deinitialize();
}

FString UBRAskSubsystem::GetOpenKeyLabel() const
{
	FString L;
	if (bOpenCtrl) L += TEXT("Ctrl+");
	if (bOpenAlt) L += TEXT("Alt+");
	if (bOpenShift) L += TEXT("Shift+");
	return L + OpenKey.GetDisplayName().ToString();
}

bool UBRAskSubsystem::IsOpenChord(const FKeyEvent& E) const
{
	return E.GetKey() == OpenKey && E.IsShiftDown() == bOpenShift && E.IsControlDown() == bOpenCtrl && E.IsAltDown() == bOpenAlt;
}

void UBRAskSubsystem::ReadConfig()
{
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ask.json"));
	ConfigVersion = BRData::Version();
	bEnabled = BRData::Bool(J, TEXT("enabled"), true);
	bAutoStart = BRData::Bool(J, TEXT("autoStartBridge"), true);
	// "C", "Enter", "Shift+C", "Ctrl+Alt+K": modifiers then the key
	TArray<FString> Parts;
	BRData::Str(J, TEXT("openKey"), TEXT("Shift+C")).ParseIntoArray(Parts, TEXT("+"));
	bOpenShift = bOpenCtrl = bOpenAlt = false;
	FString KeyName = TEXT("C");
	for (int32 I = 0; I < Parts.Num(); ++I)
	{
		const FString P = Parts[I].TrimStartAndEnd();
		if (I < Parts.Num() - 1 && P.Equals(TEXT("Shift"), ESearchCase::IgnoreCase)) { bOpenShift = true; }
		else if (I < Parts.Num() - 1 && (P.Equals(TEXT("Ctrl"), ESearchCase::IgnoreCase) || P.Equals(TEXT("Control"), ESearchCase::IgnoreCase))) { bOpenCtrl = true; }
		else if (I < Parts.Num() - 1 && P.Equals(TEXT("Alt"), ESearchCase::IgnoreCase)) { bOpenAlt = true; }
		else { KeyName = P; }
	}
	const FKey K(*KeyName);
	OpenKey = K.IsValid() ? K : EKeys::C;
	if (!K.IsValid())
	{
		bOpenShift = true;
		bOpenCtrl = bOpenAlt = false;
	}
	BridgePath = BRData::Str(J, TEXT("bridge"), TEXT("~/tools/bin/br-ask-bridge"));
	Distro = BRData::Str(J, TEXT("wslDistro"), TEXT(""));
}

FString UBRAskSubsystem::AskDir() const
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("BRLive") / TEXT("ask"));
}

void UBRAskSubsystem::EnsureUi()
{
	if (Chat.IsValid() || !GEngine || !GEngine->GameViewport || !GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;
	}
	const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ask.json"));
	SBRAskChat::FStyleCfg C;
	C.Width = BRData::Num(J, TEXT("chat.width"), C.Width);
	C.MaxHeight = BRData::Num(J, TEXT("chat.maxHeight"), C.MaxHeight);
	C.FontSize = static_cast<int32>(BRData::Num(J, TEXT("chat.fontSize"), C.FontSize));
	C.FadeS = BRData::Num(J, TEXT("chat.fadeS"), C.FadeS);
	C.MaxLines = static_cast<int32>(BRData::Num(J, TEXT("chat.maxLines"), C.MaxLines));
	C.BottomPx = BRData::Num(J, TEXT("chat.bottomPx"), C.BottomPx);
	SAssignNew(Chat, SBRAskChat, this, C).Visibility(EVisibility::SelfHitTestInvisible);
	Root = Chat;
	GEngine->GameViewport->AddViewportWidgetContent(Root.ToSharedRef(), 40);
	for (const FLine& Ln : History)
	{
		Chat->AddLine(Ln.Role, Ln.Text);
	}
}

void UBRAskSubsystem::RemoveUi()
{
	if (Root.IsValid() && GEngine && GEngine->GameViewport)
	{
		GEngine->GameViewport->RemoveViewportWidgetContent(Root.ToSharedRef());
	}
	Root.Reset();
	Chat.Reset();
}

// ─── chat ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRAskSubsystem::AddLine(EBRChatRole Role, const FString& Text)
{
	FString T = Text.TrimStartAndEnd();
	if (T.IsEmpty())
	{
		return;
	}
	if (T.Len() > 1200)
	{
		T = T.Left(1200) + TEXT(" …");
	}
	History.Add({Role, T, FPlatformTime::Seconds()});
	if (History.Num() > 200)
	{
		History.RemoveAt(0, History.Num() - 200);
	}
	if (Chat.IsValid())
	{
		Chat->AddLine(Role, T);
	}
	static const TCHAR* Names[] = {TEXT("you"), TEXT("assistant"), TEXT("tool"), TEXT("error"), TEXT("system"), TEXT("script")};
	UE_LOG(LogBRAsk, Display, TEXT("chat %s: %s"), Names[static_cast<int32>(Role)], *T);
	FFileHelper::SaveStringToFile(FString::Printf(TEXT("[%s] %s: %s\n"), *FDateTime::Now().ToString(TEXT("%H:%M:%S")), Names[static_cast<int32>(Role)], *T),
	                              *(AskDir() / TEXT("chat.log")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
}

bool UBRAskSubsystem::IsChatOpen() const
{
	return Chat.IsValid() && Chat->IsOpen();
}

bool UBRAskSubsystem::IsOverChatInput(const FVector2D& ScreenPos) const
{
	return Chat.IsValid() && Chat->IsOverInput(ScreenPos);
}

void UBRAskSubsystem::FocusChatInput()
{
	if (Chat.IsValid() && Chat->IsOpen())
	{
		Chat->FocusInput();
	}
}

FString UBRAskSubsystem::DebugChatState() const
{
	if (!Chat.IsValid())
	{
		return TEXT("no chat widget");
	}
	const TSharedPtr<SEditableTextBox> In = Chat->GetInput();
	return FString::Printf(TEXT("open=%d focused=%d text=\"%s\""), Chat->IsOpen() ? 1 : 0, Chat->InputHasFocus() ? 1 : 0,
	                       In.IsValid() ? *In->GetText().ToString() : TEXT(""));
}

void UBRAskSubsystem::OpenChat()
{
	EnsureUi();
	if (!Chat.IsValid() || Chat->IsOpen())
	{
		return;
	}
	Chat->SetOpen(true);
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->FlushPressedKeys();
		bRestoreCursor = PC->bShowMouseCursor;
		PC->SetShowMouseCursor(true);
		FInputModeUIOnly M;
		M.SetWidgetToFocus(Chat->GetInput());
		M.SetLockMouseToViewportBehavior(EMouseLockMode::LockAlways);
		PC->SetInputMode(M);
	}
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetKeyboardFocus(Chat->GetInput(), EFocusCause::SetDirectly);
	}
}

void UBRAskSubsystem::CloseChat()
{
	if (!Chat.IsValid() || !Chat->IsOpen())
	{
		return;
	}
	Chat->SetOpen(false);
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->SetShowMouseCursor(bRestoreCursor);
		PC->SetInputMode(FInputModeGameOnly());
		PC->FlushPressedKeys();
	}
	if (FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocusToGameViewport();
	}
}

FString UBRAskSubsystem::StatusLine() const
{
	if (ActiveId.IsEmpty())
	{
		return FString();
	}
	const int32 S = static_cast<int32>(FPlatformTime::Seconds() - ActiveStart);
	const TCHAR* Dots[] = {TEXT("."), TEXT(".."), TEXT("...")};
	const FString What = !LastStatus.IsEmpty() ? LastStatus : ActiveAccepted > 0.0 ? FString(TEXT("thinking")) : FString(TEXT("waiting for the model bridge"));
	return FString::Printf(TEXT("%s%s  %d s   (/cancel to stop)%s"), *What, Dots[S % 3], S, Queue.Num() > 0 ? *FString::Printf(TEXT("  +%d queued"), Queue.Num()) : TEXT(""));
}

int32 UBRAskSubsystem::ModelIndex() const
{
	return GAskModelIndex;
}

void UBRAskSubsystem::SelectModel(int32 Index)
{
	if (Index < 0 || Index >= static_cast<int32>(UE_ARRAY_COUNT(BRChatModels))) return;
	if (Index == GAskModelIndex) return;
	// An enqueued message must never move to a different provider.
	if (IsBusy() || !Queue.IsEmpty())
	{
		AddLine(EBRChatRole::System, TEXT("Wait for the current request or use /cancel before switching models."));
		return;
	}
	GAskModelIndex = Index;
	NewSession();
	if (FCString::Strcmp(BRChatModels[Index].Alias, TEXT("deepseek")) == 0)
	{
		AddLine(EBRChatRole::System, TEXT("Refuseless will receive new prompts and game context. Your OpenCode provider account is used for billing."));
	}
}

void UBRAskSubsystem::Submit(const FString& InText)
{
	const FString Text = InText.TrimStartAndEnd();
	if (Text.IsEmpty())
	{
		return;
	}
	EnsureUi();
	if (Text.StartsWith(TEXT("/")))
	{
		FString Cmd, Rest;
		if (!Text.Split(TEXT(" "), &Cmd, &Rest))
		{
			Cmd = Text;
		}
		Cmd = Cmd.ToLower();
		if (Cmd == TEXT("/model") || Cmd == TEXT("/models"))
		{
			Rest = Rest.TrimStartAndEnd().ToLower();
			if (Rest.IsEmpty())
			{
				AddLine(EBRChatRole::System, FString::Printf(TEXT("Using %s. Choose /model default, haiku, sonnet, opus or deepseek. F6 cycles models."), BRChatModels[ModelIndex()].Label));
				return;
			}
			for (int32 I = 0; I < static_cast<int32>(UE_ARRAY_COUNT(BRChatModels)); ++I)
			{
				const FBRChatModel& M = BRChatModels[I];
				if (Rest == M.Id || Rest == M.Alias || Rest.Equals(M.Label, ESearchCase::IgnoreCase) ||
				    (FString(M.Id).StartsWith(TEXT("claude-")) && Rest == FString(M.Alias) + TEXT("-5.5")) ||
				    (Rest == TEXT("refuseless") && FString(M.Alias) == TEXT("deepseek")))
				{
					SelectModel(I);
					return;
				}
			}
			AddLine(EBRChatRole::Error, TEXT("Unknown model. Use /model to list choices."));
		}
		else if (Cmd == TEXT("/cancel") || Cmd == TEXT("/stop"))
		{
			Cancel();
		}
		else if (Cmd == TEXT("/new"))
		{
			NewSession();
		}
		else if (Cmd == TEXT("/lua"))
		{
			AddLine(EBRChatRole::You, Text);
			if (UBRScriptSubsystem* S = GetWorld()->GetSubsystem<UBRScriptSubsystem>())
			{
				bool bOk = false;
				const FString Out = S->RunConsole(Rest, bOk);
				if (bOk)
				{
					AddLine(EBRChatRole::System, Out.IsEmpty() ? FString(TEXT("ok")) : Out);
				}
				// errors are already reported by the script subsystem
			}
		}
		else if (Cmd == TEXT("/status"))
		{
			FString Ev;
			const bool bRead = !ActiveId.IsEmpty() && ReadShared(AskDir() / (ActiveId + TEXT(".events.jsonl")), Ev);
			AddLine(EBRChatRole::System, FString::Printf(TEXT("model %s | bridge %s %s | session %s | world %s | active '%s' accepted %d events read %d (file read %d, %d chars)"),
			                                             BRChatModels[ModelIndex()].Id, *BridgeState, *BridgeMessage, *GSessionId.Left(8), *GetWorld()->GetName(), *ActiveId, ActiveAccepted > 0.0 ? 1 : 0,
			                                             EventLines, bRead ? 1 : 0, Ev.Len()));
		}
		else
		{
			AddLine(EBRChatRole::System, TEXT("Enter sends a request to the selected model. /model lists choices. ")
				TEXT("/cancel stops the current request, /new starts a fresh conversation, /lua <code> runs Lua directly, /status shows the bridge."));
		}
		return;
	}
	if (!bEnabled)
	{
		AddLine(EBRChatRole::Error, TEXT("ask is disabled (Config/BRData/ask.json \"enabled\")"));
		return;
	}
	AddLine(EBRChatRole::You, Text);
	if (!ActiveId.IsEmpty())
	{
		Queue.Add(Text);
		AddLine(EBRChatRole::System, TEXT("(queued: the previous request is still running)"));
		return;
	}
	Send(Text);
}

void UBRAskSubsystem::Send(const FString& Text)
{
	if (!IsBridgeAlive())
	{
		LaunchBridge(TEXT("request"));
	}
	ActiveId = FString::Printf(TEXT("r%04d_%s"), ++GRequestSerial, *FDateTime::Now().ToString(TEXT("%H%M%S")));
	ActiveText = Text;
	ActiveStart = FPlatformTime::Seconds();
	ActiveAccepted = 0.0;
	EventLines = 0;
	LastStatus.Reset();
	LastReplyText.Reset();

	TSharedPtr<FJsonObject> Req = MakeShared<FJsonObject>();
	Req->SetStringField(TEXT("id"), ActiveId);
	Req->SetStringField(TEXT("session"), GSessionId);
	Req->SetStringField(TEXT("model"), BRChatModels[ModelIndex()].Id);
	Req->SetStringField(TEXT("text"), Text);
	Req->SetStringField(TEXT("time"), FDateTime::Now().ToString(TEXT("%Y-%m-%d %H:%M:%S")));
	Req->SetStringField(TEXT("projectWin"), FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));
	Req->SetObjectField(TEXT("context"), BuildContext());
	if (!WriteAtomic(AskDir() / (ActiveId + TEXT(".req.json")), JsonToString(Req)))
	{
		AddLine(EBRChatRole::Error, FString::Printf(TEXT("could not write the request to %s"), *AskDir()));
		ActiveId.Reset();
		return;
	}
	UE_LOG(LogBRAsk, Log, TEXT("ask %s sent (session %s, world %s, subsystem %p): %s"), *ActiveId, *GSessionId, *GetWorld()->GetName(), this, *Text);
}

void UBRAskSubsystem::Cancel()
{
	Queue.Reset();
	if (ActiveId.IsEmpty())
	{
		AddLine(EBRChatRole::System, TEXT("nothing to cancel"));
		return;
	}
	FFileHelper::SaveStringToFile(TEXT("cancel"), *(AskDir() / (ActiveId + TEXT(".cancel"))));
	LastStatus = TEXT("cancelling");
	CancelAt = FPlatformTime::Seconds();
	if (ActiveAccepted <= 0.0)
	{
		IFileManager::Get().Delete(*(AskDir() / (ActiveId + TEXT(".req.json"))), false, true, true);
		FinishActive(false, TEXT("cancelled"));
	}
}

void UBRAskSubsystem::NewSession()
{
	GSessionId = NewSessionId();
	AddLine(EBRChatRole::System, FString::Printf(TEXT("%s selected. New conversation %s."), BRChatModels[ModelIndex()].Label, *GSessionId.Left(8)));
}

void UBRAskSubsystem::FinishActive(bool bOk, const FString& Text)
{
	const double Took = FPlatformTime::Seconds() - ActiveStart;
	if (Text == TEXT("cancelled"))
	{
		AddLine(EBRChatRole::System, FString::Printf(TEXT("cancelled after %.0f s"), Took));
	}
	else if (bOk)
	{
		if (!Text.IsEmpty() && Text.TrimStartAndEnd() != LastReplyText.TrimStartAndEnd())
		{
			AddLine(EBRChatRole::Assistant, Text);
		}
		AddLine(EBRChatRole::Tool, FString::Printf(TEXT("done in %.0f s"), Took));
	}
	else
	{
		AddLine(EBRChatRole::Error, Text.IsEmpty() ? FString(TEXT("model request failed")) : Text);
	}
	UE_LOG(LogBRAsk, Log, TEXT("ASKLAT %s %s %.1f s (bridge pickup %.1f s): %s"), *ActiveId, bOk ? TEXT("ok") : TEXT("FAILED"), Took,
	       ActiveAccepted > 0.0 ? ActiveAccepted - ActiveStart : -1.0, *ActiveText);
	ActiveId.Reset();
	ActiveText.Reset();
	LastStatus.Reset();
	CancelAt = 0.0;
	if (Queue.Num() > 0)
	{
		const FString Next = Queue[0];
		Queue.RemoveAt(0);
		Send(Next);
	}
}

// ─── events from the bridge ─────────────────────────────────────────────────────────────────────────────────────────
void UBRAskSubsystem::PollEvents()
{
	if (ActiveId.IsEmpty())
	{
		return;
	}
	const FString Path = AskDir() / (ActiveId + TEXT(".events.jsonl"));
	FString Text;
	const bool bRead = ReadShared(Path, Text);
	if (!bRead && !bReadWarned && IFileManager::Get().FileExists(*Path))
	{
		bReadWarned = true;
		UE_LOG(LogBRAsk, Log, TEXT("cannot read %s yet (in use?)"), *Path);   // W12 SWEEP: benign (the bridge is writing; the next poll reads it): Log, not Warning
	}
	if (bRead)
	{
		TArray<FString> Ls;
		Text.ParseIntoArray(Ls, TEXT("\n"), false);
		// with InCullEmpty=false the element after the last '\n' is either "" (text ends with a newline) or a line still
		// being written: never consume it (its index is where the next complete line will appear)
		const int32 Complete = Ls.Num() - 1;
		for (int32 I = EventLines; I < Complete; ++I)
		{
			const FString Ln = Ls[I].TrimStartAndEnd();
			EventLines = I + 1;
			if (Ln.IsEmpty())
			{
				continue;
			}
			TSharedPtr<FJsonObject> E;
			const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Ln);
			if (!FJsonSerializer::Deserialize(R, E) || !E.IsValid())
			{
				continue;
			}
			const FString T = BRData::Str(E, TEXT("t"));
			const FString Msg = BRData::Str(E, TEXT("text"));
			if (T == TEXT("accepted"))
			{
				ActiveAccepted = FPlatformTime::Seconds();
				LastStatus = TEXT("thinking");
			}
			else if (T == TEXT("status"))
			{
				LastStatus = Msg;
			}
			else if (T == TEXT("tool"))
			{
				// LEAD 2026-11-28: the user read raw tool lines ("running cd ...; grep ...", "(blocked: Permission to use Bash ...)")
				// as errors. Show only in-game actions in the panel; everything else stays a status line + the log.
				if (Msg.StartsWith(TEXT("game:")))
				{
					AddLine(EBRChatRole::Tool, Msg);
				}
				else
				{
					UE_LOG(LogBRAsk, Log, TEXT("chat tool (hidden): %s"), *Msg);
				}
				LastStatus = Msg.StartsWith(TEXT("(blocked")) ? FString(TEXT("working")) : Msg.Left(80);
			}
			else if (T == TEXT("text"))
			{
				AddLine(EBRChatRole::Assistant, Msg);
				LastReplyText = Msg;
			}
			else if (T == TEXT("error"))
			{
				AddLine(EBRChatRole::Error, Msg);
			}
			else if (T == TEXT("done"))
			{
				FinishActive(BRData::Bool(E, TEXT("ok"), false), Msg);
				return;
			}
			else if (T == TEXT("cancelled"))
			{
				FinishActive(false, TEXT("cancelled"));
				return;
			}
		}
	}
	// cancel requested but the bridge does not answer / the bridge died while working
	const double NowS = FPlatformTime::Seconds();
	if (CancelAt > 0.0 && NowS - CancelAt > 8.0)
	{
		FinishActive(false, TEXT("cancelled"));
		return;
	}
	if (ActiveAccepted > 0.0 && !IsBridgeAlive() && NowS - LastBridgeAlive > 30.0)
	{
		FinishActive(false, TEXT("the model bridge stopped while working on this request - ask again"));
		return;
	}
	// no bridge picked it up
	const double Wait = FPlatformTime::Seconds() - ActiveStart;
	if (ActiveAccepted <= 0.0 && Wait > 75.0)
	{
		IFileManager::Get().Delete(*(AskDir() / (ActiveId + TEXT(".req.json"))), false, true, true);
		FinishActive(false, FString::Printf(TEXT("the model bridge did not pick up the request (%s). It is started through wsl.exe with %s; check ~/.cache/br-ask/*.log in WSL."),
		                                    BridgeMessage.IsEmpty() ? TEXT("bridge not running") : *BridgeMessage, *BridgePath));
	}
}

// ─── bridge process ─────────────────────────────────────────────────────────────────────────────────────────────────
void UBRAskSubsystem::Heartbeat()
{
	FFileHelper::SaveStringToFile(FString::Printf(TEXT("{\"pid\": %u, \"session\": \"%s\", \"time\": \"%s\"}"), FPlatformProcess::GetCurrentProcessId(), *GSessionId,
	                                              *FDateTime::Now().ToString()),
	                              *(AskDir() / TEXT("game.alive")));
}

bool UBRAskSubsystem::IsBridgeAlive() const
{
	const FDateTime T = IFileManager::Get().GetTimeStamp(*(AskDir() / TEXT("bridge.json")));
	return T != FDateTime::MinValue() && (FDateTime::UtcNow() - T).GetTotalSeconds() < 12.0;
}

void UBRAskSubsystem::PollBridgeStatus()
{
	const bool bAlive = IsBridgeAlive();
	if (bAlive)
	{
		LastBridgeAlive = FPlatformTime::Seconds();
	}
	const TSharedPtr<FJsonObject> J = bAlive ? ReadSharedJson(AskDir() / TEXT("bridge.json")) : nullptr;
	const FString State = J ? BRData::Str(J, TEXT("state")) : FString(TEXT("down"));
	const FString Msg = J ? BRData::Str(J, TEXT("message")) : FString();
	if (State != BridgeState || (Msg != BridgeMessage && State != TEXT("busy")))
	{
		if (State == TEXT("ready") && BridgeState != TEXT("busy"))
		{
			AddLine(EBRChatRole::System, FString::Printf(TEXT("Connected · %s"), *Msg));
		}
		else if (State == TEXT("auth_error") || State == TEXT("error"))
		{
			AddLine(EBRChatRole::Error, Msg);
		}
		else if (State == TEXT("down") && bBridgeWasAlive)
		{
			AddLine(EBRChatRole::System, TEXT("model bridge stopped"));
		}
		BridgeState = State;
		BridgeMessage = Msg;
	}
	bBridgeWasAlive = bAlive;
}

void UBRAskSubsystem::LaunchBridge(const TCHAR* Why)
{
	const double Now = FPlatformTime::Seconds();
	if (Now - LastLaunch < 25.0)
	{
		return;
	}
	LastLaunch = Now;
	++LaunchCount;
#if PLATFORM_WINDOWS
	FString Wsl = FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("SystemRoot")), TEXT("System32"), TEXT("wsl.exe"));
	if (!FPaths::FileExists(Wsl))
	{
		Wsl = TEXT("C:\\Windows\\System32\\wsl.exe");
	}
	const FString Proj = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	FString Bridge = BridgePath.Replace(TEXT("'"), TEXT(""));
	if (Bridge.StartsWith(TEXT("~/")))
	{
		Bridge = TEXT("\"$HOME\"/") + Bridge.Mid(2);
	}
	const FString Inner = FString::Printf(TEXT("exec %s --project-win '%s' --game-pid %u"), *Bridge, *Proj.Replace(TEXT("'"), TEXT("")), FPlatformProcess::GetCurrentProcessId());
	const FString Args = FString::Printf(TEXT("%s-e bash -lc \"%s\""), Distro.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("-d %s "), *Distro), *Inner.Replace(TEXT("\""), TEXT("\\\"")));
	uint32 Pid = 0;
	FProcHandle H = FPlatformProcess::CreateProc(*Wsl, *Args, true, true, true, &Pid, 0, nullptr, nullptr, nullptr);
	if (H.IsValid())
	{
		UE_LOG(LogBRAsk, Log, TEXT("launched the model bridge (%s): %s %s (pid %u)"), Why, *Wsl, *Args, Pid);
		FPlatformProcess::CloseProc(H);
		if (BridgeState.IsEmpty() || BridgeState == TEXT("down"))
		{
			AddLine(EBRChatRole::System, TEXT("starting the model bridge (WSL)..."));
		}
	}
	else
	{
		UE_LOG(LogBRAsk, Error, TEXT("could not start %s %s"), *Wsl, *Args);
		AddLine(EBRChatRole::Error, FString::Printf(TEXT("could not start the model bridge (%s). Is WSL installed?"), *Wsl));
	}
#else
	AddLine(EBRChatRole::Error, TEXT("the model bridge needs Windows + WSL"));
#endif
}

// ─── context snapshot for the selected model ────────────────────────────────────────────────────────────────────────────────────
TSharedPtr<FJsonObject> UBRAskSubsystem::BuildContext() const
{
	TSharedPtr<FJsonObject> C = MakeShared<FJsonObject>();
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	FVector Eye = FVector::ZeroVector;
	FRotator Rot = FRotator::ZeroRotator;
	if (PC)
	{
		PC->GetPlayerViewPoint(Eye, Rot);
		TSharedPtr<FJsonObject> P = MakeShared<FJsonObject>();
		P->SetArrayField(TEXT("eyeCm"), VecJson(Eye));
		P->SetArrayField(TEXT("viewDir"), DirJson(Rot.Vector()));
		P->SetNumberField(TEXT("yawDeg"), FMath::RoundToDouble(Rot.Yaw * 10.0) / 10.0);
		P->SetNumberField(TEXT("pitchDeg"), FMath::RoundToDouble(Rot.Pitch * 10.0) / 10.0);
		if (APawn* Pawn = PC->GetPawn())
		{
			P->SetArrayField(TEXT("feetCm"), VecJson(Pawn->GetActorLocation() - FVector(0, 0, Pawn->GetSimpleCollisionHalfHeight())));
		}
		FHitResult Hit;
		FCollisionQueryParams Q(SCENE_QUERY_STAT(BRAskLook), true, PC->GetPawn());
		if (W->LineTraceSingleByChannel(Hit, Eye, Eye + Rot.Vector() * 300000.0, ECC_Visibility, Q) && Hit.GetActor())
		{
			TSharedPtr<FJsonObject> L = MakeShared<FJsonObject>();
			const AActor* A = Hit.GetActor();
			L->SetStringField(TEXT("name"), A->GetName());
			L->SetStringField(TEXT("spawnable"), AskTagValue(A, TEXT("BRSpawn=")));
			L->SetStringField(TEXT("material"), AskTagValue(A, TEXT("BRMat=")));
			L->SetArrayField(TEXT("hitCm"), VecJson(Hit.ImpactPoint));
			L->SetNumberField(TEXT("distM"), FMath::RoundToDouble(Hit.Distance) / 100.0);
			P->SetObjectField(TEXT("crosshairOn"), L);
		}
		C->SetObjectField(TEXT("player"), P);
	}
	if (UBRScriptSubsystem* S = W ? W->GetSubsystem<UBRScriptSubsystem>() : nullptr)
	{
		TArray<TSharedPtr<FJsonValue>> Shots;
		for (const FBRShotCard& K : S->RecentShots())
		{
			Shots.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("#%d %s -> %s at (%.0f, %.0f, %.0f) %.0f m, %.0f m/s"), K.N, *K.Gun, *K.Result,
			                                                       K.ImpactCm.X, K.ImpactCm.Y, K.ImpactCm.Z, K.RangeM, K.ImpactVelMs)));
		}
		C->SetArrayField(TEXT("recentShots"), Shots);
		TArray<TSharedPtr<FJsonValue>> Errs;
		for (const FString& E : S->RecentErrors(300.0))
		{
			Errs.Add(MakeShared<FJsonValueString>(E.Left(400)));
		}
		C->SetArrayField(TEXT("recentScriptErrors"), Errs);
		C->SetStringField(TEXT("scripts"), S->Status());
	}
	// spawned objects: counts + the nearest ones
	TMap<FString, int32> Counts;
	TArray<TPair<double, const AActor*>> Near;
	if (W)
	{
		static const FName Tag(TEXT("BRSpawned"));
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			if (!It->ActorHasTag(Tag) || It->IsHidden())
			{
				continue;
			}
			Counts.FindOrAdd(AskTagValue(*It, TEXT("BRSpawn=")))++;
			Near.Emplace(FVector::Dist(UBRScriptSubsystem::ObjectPos(*It), Eye), *It);
		}
	}
	Near.Sort([](const TPair<double, const AActor*>& A, const TPair<double, const AActor*>& B) { return A.Key < B.Key; });
	TSharedPtr<FJsonObject> Sp = MakeShared<FJsonObject>();
	TSharedPtr<FJsonObject> Cn = MakeShared<FJsonObject>();
	for (const auto& KV : Counts)
	{
		Cn->SetNumberField(KV.Key, KV.Value);
	}
	Sp->SetObjectField(TEXT("counts"), Cn);
	TArray<TSharedPtr<FJsonValue>> NearJ;
	for (int32 I = 0; I < FMath::Min(12, Near.Num()); ++I)
	{
		const AActor* A = Near[I].Value;
		const FVector Pa = UBRScriptSubsystem::ObjectPos(const_cast<AActor*>(A));
		NearJ.Add(MakeShared<FJsonValueString>(FString::Printf(TEXT("%s (%s) at (%.0f, %.0f, %.0f), %.1f m"), *A->GetName(), *AskTagValue(A, TEXT("BRSpawn=")),
		                                                       Pa.X, Pa.Y, Pa.Z, Near[I].Key / 100.0)));
	}
	Sp->SetArrayField(TEXT("nearest"), NearJ);
	C->SetObjectField(TEXT("spawned"), Sp);
	// data errors seen recently
	TArray<TSharedPtr<FJsonValue>> DataErr;
	const double Now = FPlatformTime::Seconds();
	for (const FLine& Ln : History)
	{
		if (Ln.Role == EBRChatRole::Error && Now - Ln.Time < 300.0 && Ln.Text.StartsWith(TEXT("data ")))
		{
			DataErr.Add(MakeShared<FJsonValueString>(Ln.Text.Left(400)));
		}
	}
	C->SetArrayField(TEXT("recentDataErrors"), DataErr);
	C->SetNumberField(TEXT("dataVersion"), BRData::Version());
	return C;
}

// ─── tick ───────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRAskSubsystem::PullScriptLines()
{
	UBRScriptSubsystem* S = GetWorld()->GetSubsystem<UBRScriptSubsystem>();
	if (!S)
	{
		return;
	}
	for (const FBRScriptLine& Ln : S->GetLines())
	{
		if (Ln.Serial <= ScriptLineSeen)
		{
			continue;
		}
		ScriptLineSeen = Ln.Serial;
		AddLine(Ln.Kind == 1 ? EBRChatRole::Error : Ln.Kind == 3 ? EBRChatRole::Script : EBRChatRole::System, Ln.Text);
	}
}

void UBRAskSubsystem::PullLogLines()
{
	if (!LogCapture)
	{
		return;
	}
	TArray<FString> Ls;
	LogCapture->Take(Ls);
	for (const FString& Ln : Ls)
	{
		bool bDup = false;
		const double Now = FPlatformTime::Seconds();
		for (int32 I = History.Num() - 1; I >= 0 && Now - History[I].Time < 10.0; --I)
		{
			bDup |= History[I].Text == Ln;
		}
		if (!bDup)
		{
			AddLine(Ln.StartsWith(TEXT("data error")) ? EBRChatRole::Error : EBRChatRole::System, Ln);
		}
	}
}

void UBRAskSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	Age += DeltaTime;
	if (ConfigVersion != BRData::Version())
	{
		ReadConfig();
	}
	EnsureUi();
	const double Now = FPlatformTime::Seconds();
	if (Now - LastHeartbeat > 2.0)
	{
		LastHeartbeat = Now;
		Heartbeat();
	}
	if (Now - LastStatusPoll > 1.0)
	{
		LastStatusPoll = Now;
		PollBridgeStatus();
		if (bEnabled && bAutoStart && !bAutoStarted && Age > 4.0)
		{
			bAutoStarted = true;
			if (!IsBridgeAlive())
			{
				LaunchBridge(TEXT("game start"));
			}
		}
		else if (!ActiveId.IsEmpty() && !IsBridgeAlive())
		{
			LaunchBridge(TEXT("bridge not running"));
		}
	}
	PollEvents();
	PullScriptLines();
	PullLogLines();
}

// ─── console ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
	UBRAskSubsystem* AskOf(UWorld* W)
	{
		if (!W && GEngine)
		{
			for (const FWorldContext& C : GEngine->GetWorldContexts())
			{
				if (C.WorldType == EWorldType::Game || C.WorldType == EWorldType::PIE)
				{
					W = C.World();
					break;
				}
			}
		}
		return W ? W->GetSubsystem<UBRAskSubsystem>() : nullptr;
	}

	bool AskExec(UWorld* InWorld, const TCHAR* Cmd, FOutputDevice& Ar)
	{
		const TCHAR* Str = Cmd;
		while (FChar::IsWhitespace(*Str)) ++Str;
		FString Tok;
		while (*Str && !FChar::IsWhitespace(*Str)) Tok.AppendChar(*Str++);
		if (!Tok.Equals(TEXT("ask"), ESearchCase::IgnoreCase))
		{
			return false;
		}
		const FString Rest = FString(Str).TrimStartAndEnd();
		UBRAskSubsystem* A = AskOf(InWorld);
		if (!A)
		{
			Ar.Log(TEXT("ask: no game world"));
			return true;
		}
		if (Rest.IsEmpty())
		{
			A->OpenChat();
			return true;
		}
		A->Submit(Rest);
		Ar.Log(FString::Printf(TEXT("ask: sent \"%s\""), *Rest));
		return true;
	}
	FStaticSelfRegisteringExec GAskExec(&AskExec);

	FAutoConsoleCommandWithWorldAndArgs GAskModel(TEXT("ask.model"), TEXT("Select a model or list choices"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (UBRAskSubsystem* A = AskOf(W)) A->Submit(TEXT("/model ") + FString::Join(Args, TEXT(" ")));
		}));
	FAutoConsoleCommandWithWorldAndArgs GAskCancel(TEXT("ask.cancel"), TEXT("Stop the running model request"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UBRAskSubsystem* A = AskOf(W)) A->Cancel(); }));
	FAutoConsoleCommandWithWorldAndArgs GAskNew(TEXT("ask.new"), TEXT("Start a fresh conversation"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UBRAskSubsystem* A = AskOf(W)) A->NewSession(); }));
	// Self-test of the real input path (key-down through the preprocessor, the chord's own char, a focus steal by the
	// viewport, typed characters through Slate's routing): logs "ask.typetest ..." lines, then closes with Esc.
	FAutoConsoleCommandWithWorldAndArgs GAskTypeTest(TEXT("ask.typetest"), TEXT("Self-test: Shift+C, viewport steals focus, type text, log the box, Esc"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			UBRAskSubsystem* A = AskOf(W);
			if (!A || !FSlateApplication::IsInitialized())
			{
				return;
			}
			const FString Text = Args.Num() ? FString::Join(Args, TEXT(" ")) : FString(TEXT("hello claude"));
			const TWeakObjectPtr<UBRAskSubsystem> WA = A;
			const TSharedRef<int32> Step = MakeShared<int32>(0);
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WA, Text, Step](float) -> bool
			{
				UBRAskSubsystem* O = WA.Get();
				if (!O || !FSlateApplication::IsInitialized())
				{
					return false;
				}
				FSlateApplication& S = FSlateApplication::Get();
				const FModifierKeysState Shift(true, false, false, false, false, false, false, false, false);
				const FModifierKeysState None;
				switch ((*Step)++)
				{
				case 0:
					O->CloseChat();
					return true;
				case 1:
					S.ProcessKeyDownEvent(FKeyEvent(EKeys::C, Shift, 0, false, 'C', 'C'));
					S.ProcessKeyCharEvent(FCharacterEvent(TEXT('C'), Shift, 0, false));
					S.ProcessKeyUpEvent(FKeyEvent(EKeys::C, Shift, 0, false, 'C', 'C'));
					UE_LOG(LogBRAsk, Display, TEXT("ask.typetest opened: %s"), *O->DebugChatState());
					S.SetAllUserFocusToGameViewport();   // what used to happen: the box never kept the keyboard
					return true;
				case 2:
					for (const TCHAR Ch : Text)
					{
						S.ProcessKeyCharEvent(FCharacterEvent(Ch, None, 0, false));
					}
					return true;
				default:
					UE_LOG(LogBRAsk, Display, TEXT("ask.typetest typed: %s -> %s"), *O->DebugChatState(),
					       O->DebugChatState().Contains(FString::Printf(TEXT("text=\"%s\""), *Text)) ? TEXT("PASS") : TEXT("FAIL"));
					S.ProcessKeyDownEvent(FKeyEvent(EKeys::Escape, None, 0, false, 0, 0));
					UE_LOG(LogBRAsk, Display, TEXT("ask.typetest closed: %s"), *O->DebugChatState());
					return false;
				}
			}), 0.25f);
		}));
	FAutoConsoleCommandWithWorldAndArgs GAskOpen(TEXT("ask.open"), TEXT("Open the chat box"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UBRAskSubsystem* A = AskOf(W)) A->OpenChat(); }));
	FAutoConsoleCommandWithWorldAndArgs GAskClose(TEXT("ask.close"), TEXT("Close the chat box"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UBRAskSubsystem* A = AskOf(W)) A->CloseChat(); }));
	FAutoConsoleCommandWithWorldAndArgs GAskStatus(TEXT("ask.status"), TEXT("model bridge / request status"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>&, UWorld* W) { if (UBRAskSubsystem* A = AskOf(W)) A->Submit(TEXT("/status")); }));
}
