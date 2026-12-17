// Shift+C opens the live range assistant. Local commands include /model, /new,
// /cancel, /status and /lua. Saved/BRLive/ask carries requests and events
// between the game and the WSL worker in Tools/Ask. Each provider uses its
// own login and receives a fresh conversation when the model changes.
#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "Subsystems/WorldSubsystem.h"
#include "BRAskSubsystem.generated.h"

class SBRAskChat;
class FBRAskInput;
class FBRAskLogCapture;
class FJsonObject;
class SWidget;

BALLISTICRANGEUE_API DECLARE_LOG_CATEGORY_EXTERN(LogBRAsk, Log, All);

enum class EBRChatRole : uint8
{
	You,
	Assistant,
	Tool,
	Error,
	System,
	Script,
};

struct FBRChatModel
{
	const TCHAR* Id;
	const TCHAR* Label;
	const TCHAR* Alias;
};

inline constexpr FBRChatModel BRChatModels[] = {
	{TEXT("default"), TEXT("Default"), TEXT("default")},
	{TEXT("claude-haiku-5-5"), TEXT("Haiku 5.5"), TEXT("haiku")},
	{TEXT("claude-sonnet-5-5"), TEXT("Sonnet 5.5"), TEXT("sonnet")},
	{TEXT("claude-opus-5-5"), TEXT("Opus 5.5"), TEXT("opus")},
	{TEXT("refuseless/deepseek-v4.1-flash-abliterated"), TEXT("DeepSeek V4.1 Flash 1214"), TEXT("deepseek")}
};

UCLASS()
class BALLISTICRANGEUE_API UBRAskSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()
public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(UBRAskSubsystem, STATGROUP_Tickables); }
	virtual bool IsTickableInEditor() const override { return false; }
	virtual bool DoesSupportWorldType(const EWorldType::Type T) const override { return T == EWorldType::Game || T == EWorldType::PIE; }

	static UBRAskSubsystem* Get(const UObject* WorldContext);

	/** Chat box / `ask` console command. Lines starting with "/" are local commands (/lua, /cancel, /new, /help). */
	void Submit(const FString& Text);
	int32 ModelIndex() const;
	void SelectModel(int32 Index);
	void Cancel();
	void NewSession();
	void OpenChat();
	void CloseChat();
	bool IsChatOpen() const;
	/** Click handling while the chat is open: points over the text box reach it, other clicks refocus it. */
	bool IsOverChatInput(const FVector2D& ScreenPos) const;
	void FocusChatInput();
	/** "open=1 focused=1 text=..." for the ask.typetest self-test. */
	FString DebugChatState() const;
	void AddLine(EBRChatRole Role, const FString& Text);
	FString StatusLine() const;
	bool IsBusy() const { return !ActiveId.IsEmpty(); }
	FKey GetOpenKey() const { return OpenKey; }
	/** "Shift+C" style label of the open chord (ask.json openKey). */
	FString GetOpenKeyLabel() const;
	/** True if the key event is exactly the open chord (key + the configured modifiers, no others). */
	bool IsOpenChord(const FKeyEvent& E) const;

private:
	struct FLine
	{
		EBRChatRole Role;
		FString Text;
		double Time;
	};
	void ReadConfig();
	void EnsureUi();
	void RemoveUi();
	void Heartbeat();
	void PollBridgeStatus();
	bool IsBridgeAlive() const;
	void LaunchBridge(const TCHAR* Why);
	void Send(const FString& Text);
	void PollEvents();
	void FinishActive(bool bOk, const FString& Text);
	TSharedPtr<FJsonObject> BuildContext() const;
	void PullScriptLines();
	void PullLogLines();
	FString AskDir() const;

	bool bRestoreCursor = false;
	TSharedPtr<SBRAskChat> Chat;
	TSharedPtr<SWidget> Root;
	TSharedPtr<FBRAskInput> Input;
	TSharedPtr<FBRAskLogCapture> LogCapture;
	TArray<FLine> History;
	TArray<FString> Queue;

	// active request
	FString ActiveId;
	FString ActiveText;
	double ActiveStart = 0.0;
	double ActiveAccepted = 0.0;
	int32 EventLines = 0;
	FString LastStatus;
	FString LastReplyText;
	double CancelAt = 0.0;
	bool bReadWarned = false;
	double LastBridgeAlive = 0.0;

	// bridge
	double LastLaunch = -1000.0;
	double LastHeartbeat = -1000.0;
	double LastStatusPoll = -1000.0;
	FString BridgeState;
	FString BridgeMessage;
	bool bBridgeWasAlive = false;
	bool bAutoStarted = false;
	int32 LaunchCount = 0;

	// config
	bool bEnabled = true;
	bool bAutoStart = true;
	FKey OpenKey;
	bool bOpenShift = false, bOpenCtrl = false, bOpenAlt = false;   // LEAD: modifiers of the open chord ("Shift+C")
	FString BridgePath;
	FString Distro;
	int32 ConfigVersion = -1;
	int32 ScriptLineSeen = 0;
	double Age = 0.0;
};
