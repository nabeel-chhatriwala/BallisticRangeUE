// SBRAskChat (ASK) — the unobtrusive chat panel of the in-game Shift+C console (pure Slate, added to the game
// viewport by UBRAskSubsystem). Bottom-left above the weapon panel; fades out when idle and closed.
#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Ask/BRAskSubsystem.h"

class SEditableTextBox;
class SScrollBox;
class SVerticalBox;
class SHorizontalBox;
class STextBlock;
class SBorder;

class SBRAskChat : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SBRAskChat) {}
	SLATE_END_ARGS()

	struct FStyleCfg
	{
		float Width = 640.f;
		float MaxHeight = 380.f;
		int32 FontSize = 11;
		float FadeS = 14.f;
		int32 MaxLines = 80;
		float BottomPx = 190.f;
	};

	void Construct(const FArguments& InArgs, UBRAskSubsystem* InOwner, const FStyleCfg& InCfg);
	void AddLine(EBRChatRole Role, const FString& Text);
	void SetStatus(const FString& Text);
	void SetOpen(bool bInOpen);
	bool IsOpen() const { return bOpen; }
	TSharedPtr<SEditableTextBox> GetInput() const { return Input; }
	void Poke() { LastActivity = FPlatformTime::Seconds(); }
	/** Gives the text box keyboard focus (re-asserted every frame while open: a collapsed panel cannot take focus). */
	void FocusInput();
	bool InputHasFocus() const;
	/** Screen-space point over the text box (clicks there go to it, everything else is swallowed while open). */
	bool IsOverInput(const FVector2D& ScreenPos) const;

	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

private:
	void OnCommitted(const FText& Text, ETextCommit::Type Type);
	FReply OnInputKeyChar(const FGeometry& Geo, const FCharacterEvent& E);

	TWeakObjectPtr<UBRAskSubsystem> Owner;
	FStyleCfg Cfg;
	TSharedPtr<SBorder> Panel;
	TSharedPtr<SHorizontalBox> ModelRow;
	TSharedPtr<SScrollBox> Scroll;
	TSharedPtr<SVerticalBox> List;
	TSharedPtr<STextBlock> Status;
	TSharedPtr<SWidget> InputRow;
	TSharedPtr<SEditableTextBox> Input;
	TArray<TSharedPtr<SWidget>> Rows;
	FString StatusText;
	double LastActivity = 0.0;
	double OpenedAt = 0.0;
	float Alpha = 0.f;
	bool bOpen = false;
	bool bEatOpenChar = false;   // the open chord's own character (Shift+C -> 'C') arrives after the key-down
	TCHAR OpenChar = 0;
};
