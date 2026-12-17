#include "Ask/SBRAskChat.h"

#include "Framework/Application/SlateApplication.h"
#include "Ask/BRAskSubsystem.h"   // W12 SWEEP
#include "HAL/IConsoleManager.h"   // W12 SWEEP
#include "UI/BRGameFlowSubsystem.h"   // W12 SWEEP
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	FLinearColor RoleColor(EBRChatRole R)
	{
		switch (R)
		{
		case EBRChatRole::You: return FLinearColor(1.f, 1.f, 1.f, 1.f);
		case EBRChatRole::Assistant: return FLinearColor(0.62f, 0.85f, 1.f, 1.f);
		case EBRChatRole::Tool: return FLinearColor(0.62f, 0.62f, 0.66f, 1.f);
		case EBRChatRole::Error: return FLinearColor(1.f, 0.42f, 0.38f, 1.f);
		case EBRChatRole::Script: return FLinearColor(1.f, 0.86f, 0.45f, 1.f);
		default: return FLinearColor(0.78f, 0.78f, 0.7f, 1.f);
		}
	}

	const TCHAR* RolePrefix(EBRChatRole R)
	{
		switch (R)
		{
		case EBRChatRole::You: return TEXT("you  ");
		case EBRChatRole::Assistant: return TEXT("assistant  ");
		case EBRChatRole::Tool: return TEXT("   · ");
		case EBRChatRole::Error: return TEXT("! ");
		case EBRChatRole::Script: return TEXT("script  ");
		default: return TEXT("");
		}
	}
}

void SBRAskChat::Construct(const FArguments& InArgs, UBRAskSubsystem* InOwner, const FStyleCfg& InCfg)
{
	Owner = InOwner;
	Cfg = InCfg;
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle("Regular", Cfg.FontSize);
	const FSlateFontInfo Small = FCoreStyle::GetDefaultFontStyle("Regular", FMath::Max(7, Cfg.FontSize - 2));
	const FString KeyName = InOwner ? InOwner->GetOpenKeyLabel() : FString(TEXT("Shift+C"));
	{
		FString Last = KeyName;
		int32 Plus = INDEX_NONE;
		if (KeyName.FindLastChar(TEXT('+'), Plus))
		{
			Last = KeyName.Mid(Plus + 1);
		}
		OpenChar = Last.Len() == 1 ? FChar::ToLower(Last[0]) : 0;
	}

	ChildSlot
	.HAlign(HAlign_Left)
	.VAlign(VAlign_Bottom)
	.Padding(FMargin(28.f, 0.f, 0.f, Cfg.BottomPx))
	[
		SNew(SBox)
		.WidthOverride(Cfg.Width)
		[
			SAssignNew(Panel, SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.42f))
			.Padding(FMargin(10.f, 6.f))
			.Visibility(EVisibility::Collapsed)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 4.f)
				[
					SNew(STextBlock)
					.Font(Small)
					.ColorAndOpacity(FLinearColor(0.55f, 0.6f, 0.65f, 1.f))
					.Text(FText::FromString(FString::Printf(TEXT("RANGE ASSISTANT    %s    ·    F6  model    ·    Esc  close    ·    /help"), *KeyName)))
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 5.f)
				[
					SAssignNew(ModelRow, SHorizontalBox)
					.Visibility(EVisibility::Collapsed)
				]
				+ SVerticalBox::Slot().MaxHeight(Cfg.MaxHeight)
				[
					SAssignNew(Scroll, SScrollBox)
					.ScrollBarVisibility(EVisibility::Collapsed)
					+ SScrollBox::Slot()
					[
						SAssignNew(List, SVerticalBox)
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
				[
					SAssignNew(Status, STextBlock)
					.Font(Small)
					.ColorAndOpacity(FLinearColor(0.75f, 0.8f, 0.55f, 1.f))
					.Visibility(EVisibility::Collapsed)
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 5.f, 0.f, 0.f)
				[
					SAssignNew(InputRow, SBox)
					.Visibility(EVisibility::Collapsed)
					[
						SAssignNew(Input, SEditableTextBox)
						.Font(Font)
						.HintText(FText::FromString(TEXT("Ask about the range or change the game. Type /model for choices.")))
						.ClearKeyboardFocusOnCommit(false)
						.RevertTextOnEscape(true)
						.OnTextCommitted(this, &SBRAskChat::OnCommitted)
						.OnKeyCharHandler(this, &SBRAskChat::OnInputKeyChar)
					]
				]
			]
		]
	];
	for (int32 I = 0; I < static_cast<int32>(UE_ARRAY_COUNT(BRChatModels)); ++I)
	{
		const FBRChatModel& M = BRChatModels[I];
		ModelRow->AddSlot().AutoWidth().Padding(0.f, 0.f, 5.f, 0.f)
		[
			SNew(SButton)
			.IsFocusable(false)
			.ContentPadding(FMargin(8.f, 4.f))
			.ButtonColorAndOpacity_Lambda([Weak = Owner, I]() -> FSlateColor
			{
				return FSlateColor(Weak.IsValid() && Weak->ModelIndex() == I ?
				    FLinearColor(0.16f, 0.49f, 0.69f, 1.f) : FLinearColor(0.09f, 0.115f, 0.15f, 1.f));
			})
			.OnClicked_Lambda([Weak = Owner, I]()
			{
				if (Weak.IsValid()) Weak->SelectModel(I);
				return FReply::Handled();
			})
			[
				SNew(STextBlock).Font(Small).ColorAndOpacity(FLinearColor::White).Text(FText::FromString(M.Label))
			]
		];
	}
}

void SBRAskChat::AddLine(EBRChatRole Role, const FString& Text)
{
	const FSlateFontInfo Font = FCoreStyle::GetDefaultFontStyle(Role == EBRChatRole::Tool ? "Regular" : Role == EBRChatRole::You ? "Bold" : "Regular",
	                                                            Role == EBRChatRole::Tool ? FMath::Max(7, Cfg.FontSize - 1) : Cfg.FontSize);
	TSharedRef<STextBlock> Row = SNew(STextBlock)
		.Font(Font)
		.AutoWrapText(true)
		.ColorAndOpacity(RoleColor(Role))
		.ShadowOffset(FVector2D(1.f, 1.f))
		.ShadowColorAndOpacity(FLinearColor(0.f, 0.f, 0.f, 0.7f))
		.Text(FText::FromString(FString(RolePrefix(Role)) + Text));
	List->AddSlot().AutoHeight().Padding(0.f, 1.f)[Row];
	Rows.Add(Row);
	while (Rows.Num() > Cfg.MaxLines)
	{
		List->RemoveSlot(Rows[0].ToSharedRef());
		Rows.RemoveAt(0);
	}
	Scroll->ScrollToEnd();
	Poke();
}

void SBRAskChat::SetStatus(const FString& Text)
{
	if (Text == StatusText)
	{
		return;
	}
	StatusText = Text;
	Status->SetText(FText::FromString(Text));
	Status->SetVisibility(Text.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible);
	if (!Text.IsEmpty())
	{
		Poke();
	}
}

void SBRAskChat::SetOpen(bool bInOpen)
{
	bOpen = bInOpen;
	ModelRow->SetVisibility(bOpen ? EVisibility::Visible : EVisibility::Collapsed);
	InputRow->SetVisibility(bOpen ? EVisibility::Visible : EVisibility::Collapsed);
	if (bOpen)
	{
		// Show the panel NOW (not on the next Tick): Slate cannot focus a widget inside a collapsed panel, which left
		// the text box without keyboard focus whenever the chat had faded out before it was opened.
		Alpha = 1.f;
		Panel->SetVisibility(EVisibility::Visible);
		Panel->SetRenderOpacity(1.f);
		OpenedAt = FPlatformTime::Seconds();
		bEatOpenChar = OpenChar != 0;
	}
	else
	{
		Input->SetText(FText::GetEmpty());
		bEatOpenChar = false;
	}
	Scroll->ScrollToEnd();
	Poke();
}

void SBRAskChat::FocusInput()
{
	if (Input.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().SetAllUserFocus(Input, EFocusCause::SetDirectly);
	}
}

bool SBRAskChat::InputHasFocus() const
{
	return Input.IsValid() && (Input->HasKeyboardFocus() || Input->HasFocusedDescendants());
}

bool SBRAskChat::IsOverInput(const FVector2D& ScreenPos) const
{
	return bOpen && ((Input.IsValid() && Input->GetTickSpaceGeometry().IsUnderLocation(ScreenPos)) ||
	                 (ModelRow.IsValid() && ModelRow->GetTickSpaceGeometry().IsUnderLocation(ScreenPos)));
}

FReply SBRAskChat::OnInputKeyChar(const FGeometry&, const FCharacterEvent& E)
{
	// Shift+C opens the chat on key-down; Windows then also delivers the 'C' character, which would land in the box.
	if (bEatOpenChar)
	{
		bEatOpenChar = false;
		if (FPlatformTime::Seconds() - OpenedAt < 0.5 && FChar::ToLower(E.GetCharacter()) == OpenChar)
		{
			return FReply::Handled();
		}
	}
	return FReply::Unhandled();
}

void SBRAskChat::OnCommitted(const FText& Text, ETextCommit::Type Type)
{
	if (Type != ETextCommit::OnEnter)
	{
		return;
	}
	const FString S = Text.ToString().TrimStartAndEnd();
	Input->SetText(FText::GetEmpty());
	if (UBRAskSubsystem* O = Owner.Get())
	{
		if (!S.StartsWith(TEXT("/model"), ESearchCase::IgnoreCase)) O->CloseChat();
		if (!S.IsEmpty())
		{
			O->Submit(S);
		}
	}
}

// W12 SWEEP: rollback switch (1 = the passive chat feed hides while a game menu is open)
static TAutoConsoleVariable<int32> CVarAskFeedUnderMenu(TEXT("br.ask.HideFeedUnderMenu"), 1,
	TEXT("W12 SWEEP: 1 (default) = the passive chat feed (bridge status, recent answers) is hidden while a game menu is open (it showed through the menu panels); 0 = old."));

void SBRAskChat::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	const double Now = FPlatformTime::Seconds();
	const UBRAskSubsystem* O = Owner.Get();
	const bool bBusy = O && O->IsBusy();
	if (bBusy && O)
	{
		SetStatus(O->StatusLine());
	}
	else if (!StatusText.IsEmpty() && !bBusy)
	{
		SetStatus(FString());
	}
	const float Target = (bOpen || bBusy || Now - LastActivity < Cfg.FadeS) ? 1.f : 0.f;
	Alpha = FMath::FInterpConstantTo(Alpha, Target, InDeltaTime, Target > Alpha ? 6.f : 0.8f);
	bool bShow = bOpen || (Alpha > 0.01f && Rows.Num() + (StatusText.IsEmpty() ? 0 : 1) > 0);
	if (bShow && !bOpen && O && CVarAskFeedUnderMenu.GetValueOnGameThread() != 0)
	{
		// W12 SWEEP: "starting the Claude bridge ... Claude connected: MAX plan login ..." drew under the translucent menu panels
		// (Humans / Loadout / Settings / Controls: half-covered lines). The feed waits until the menu closes.
		if (const UBRGameFlowSubsystem* Flow = UBRGameFlowSubsystem::Get(O); Flow && Flow->IsMenuOpen())
		{
			bShow = false;
		}
	}
	Panel->SetVisibility(bShow ? (bOpen ? EVisibility::Visible : EVisibility::HitTestInvisible) : EVisibility::Collapsed);
	Panel->SetRenderOpacity(bOpen ? 1.f : Alpha);
	if (bOpen && !InputHasFocus())
	{
		// Anything (the viewport grabbing focus back, a focus request that came too early) -> take it back.
		FocusInput();
	}
	if (bEatOpenChar && Now - OpenedAt > 0.5)
	{
		bEatOpenChar = false;
	}
}
