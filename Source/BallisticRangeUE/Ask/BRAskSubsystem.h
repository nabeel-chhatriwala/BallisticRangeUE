// BRAskSubsystem (ASK) — the in-game "ask Claude" console.
//
// Press Enter (Config/BRData/ask.json "openKey") to open the chat box, type a request in plain language, Enter sends it,
// Esc closes. Console: `ask <text>`, ask.cancel, ask.new (fresh Claude session), ask.open, ask.status. Chat commands:
// /lua <code>, /cancel, /new, /help.
//
// Plumbing: a request (+ a snapshot of the game state: player position / view, what the crosshair is on, recent shots,
// spawned objects, recent script / data errors) is written to Saved/BRLive/ask/<id>.req.json. The WSL bridge
// (~/tools/bin/br-ask-bridge, started by the game itself through wsl.exe, hidden, one per project, exits when the game
// stops writing Saved/BRLive/ask/game.alive) runs headless Claude Code on the user's own Claude Code (Max plan) login and
// streams progress to <id>.events.jsonl, which is shown in the chat panel. One Claude session per game run, so follow-ups
// ("make them bigger") work. Claude edits Config/BRData/** (JSON + Lua, hot reloaded) and drives the game through the
// live inbox (br-game / br-live). See Ask/ASK_GUIDE.md (Claude's system prompt) and Script/BRScriptSubsystem.h.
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
	Claude,
	Tool,
	Error,
	System,
	Script,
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
	FString LastClaudeText;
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
