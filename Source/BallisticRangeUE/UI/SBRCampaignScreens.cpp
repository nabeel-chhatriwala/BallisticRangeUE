// SBRCampaignScreens.cpp -- W13 UI (2026-12-05): the MANDATE campaign screens of SBRMenu: Campaign (+ prologue interlude),
// Briefing (dossier + voiced lines), Debrief (ANN interlude, grade, rulings, story), MissionFailed, Codex (intel files),
// Ending (+ credits), the campaign pause menu and the confirm dialog. Data: UBRCampaignUi (CORE / VOICE, demo fallback).
#include "UI/SBRMenu.h"

#include "Campaign/BRCampaignSubsystem.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateTypes.h"
#include "UI/BRCampaignUi.h"
#include "UI/SBRCampaignWidgets.h"
#include "UI/SBRGameHud.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace BRCampScr
{
FText CT(const FString& S) { return FText::FromString(S); }
FText CT(const TCHAR* S) { return FText::FromString(S); }

TSharedRef<SWidget> CText(const FText& Tx, int32 Px, const FLinearColor& C, const TCHAR* Face = TEXT("Regular"), int32 Sp = 0, bool bWrap = false)
{
	return SNew(STextBlock).Text(Tx).Font(BRUI::Font(Face, Px, Sp)).ColorAndOpacity(C).AutoWrapText(bWrap);
}
TSharedRef<SWidget> CPara(const FText& Tx, int32 Px, const FLinearColor& C)
{
	return SNew(STextBlock).Text(Tx).Font(BRUI::Font(TEXT("Regular"), Px)).ColorAndOpacity(C).AutoWrapText(true).LineHeightPercentage(1.24f);
}
TSharedRef<SWidget> CLine(const FLinearColor& C, float H = 1.f)
{
	return SNew(SBox).HeightOverride(H)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(C)];
}
TSharedRef<SWidget> CScrim(float A)
{
	return SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, A));
}
FString Clock(double S)
{
	S = FMath::Max(0.0, S);
	const int32 M = FMath::FloorToInt(S / 60.0);
	return FString::Printf(TEXT("%02d:%04.1f"), M, S - M * 60.0);
}
FString Pts(int32 P) { return P > 0 ? FString::Printf(TEXT("+%d"), P) : (P < 0 ? FString::Printf(TEXT("−%d"), -P) : FString(TEXT("0"))); }
FString Thousands(int32 V)
{
	const FString S = FString::FromInt(FMath::Abs(V));
	FString O;
	for (int32 I = 0; I < S.Len(); ++I)
	{
		if (I > 0 && (S.Len() - I) % 3 == 0) { O += TEXT(","); }
		O += S[I];
	}
	return V < 0 ? TEXT("-") + O : O;
}
/** "Paragraph one.\n\nParagraph two." -> first paragraph (teasers). */
FString FirstPara(const FString& S)
{
	int32 P = S.Find(TEXT("\n\n"));
	return P >= 0 ? S.Left(P) : S;
}
FString Excerpt(const FString& S, int32 N)
{
	FString F = FirstPara(S).Replace(TEXT("\n"), TEXT(" "));
	if (F.Len() <= N) { return F; }
	int32 Cut = N;
	while (Cut > N - 30 && Cut > 0 && F[Cut] != TEXT(' ')) { --Cut; }
	return F.Left(Cut) + TEXT("…");
}
TSharedRef<SWidget> FactRow(const FText& K, const FText& V);
TSharedRef<SScrollBox> RulingsList(const TArray<FBRJudgmentEvent>& Rs, const FText& Empty);
FString ActRoman(int32 Act)
{
	static const TCHAR* R[] = {TEXT("I"), TEXT("II"), TEXT("III"), TEXT("IV"), TEXT("V")};
	return Act >= 1 && Act <= 5 ? R[Act - 1] : FString::FromInt(Act);
}
}

// ─── framework ──────────────────────────────────────────────────────────────────────────────────────────────────────
UBRCampaignUi* SBRMenu::Camp() const
{
	using namespace BRCampScr;
	UBRGameFlowSubsystem* F = Owner.Get();
	return F ? UBRCampaignUi::Get(F) : nullptr;
}

TSharedRef<SWidget> SBRMenu::Scrolled(TSharedRef<SScrollBox> S, bool bTarget)
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	S->SetScrollBarVisibility(EVisibility::Visible);
	S->SetScrollBarThickness(FVector2D(4.f, 4.f));
	S->SetScrollBarPadding(FMargin(6.f, 0.f, 0.f, 0.f));
	if (bTarget) { ScrollTargets.Add(S); }
	TWeakPtr<SScrollBox> W = S;
	auto More = [W]() { const TSharedPtr<SScrollBox> P = W.Pin(); return P.IsValid() && P->GetScrollOffsetOfEnd() - P->GetScrollOffset() > 2.f; };
	auto Less = [W]() { const TSharedPtr<SScrollBox> P = W.Pin(); return P.IsValid() && P->GetScrollOffset() > 2.f; };
	const FLinearColor Edge(0.006f, 0.008f, 0.011f, 0.92f);
	return SNew(SOverlay)
		+ SOverlay::Slot()[S]
		+ SOverlay::Slot().VAlign(VAlign_Top).Padding(0.f, 0.f, 12.f, 0.f)
		[
			SNew(SBox).HeightOverride(26.f).Visibility_Lambda([Less]() { return Less() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			[
				SNew(SBRGradient).From(Edge).To(BRUI::WithA(Edge, 0.f))
			]
		]
		+ SOverlay::Slot().VAlign(VAlign_Bottom).Padding(0.f, 0.f, 12.f, 0.f)
		[
			SNew(SBox).HeightOverride(40.f).Visibility_Lambda([More]() { return More() ? EVisibility::HitTestInvisible : EVisibility::Collapsed; })
			[
				SNew(SOverlay)
				+ SOverlay::Slot()[SNew(SBRGradient).From(BRUI::WithA(Edge, 0.f)).To(Edge)]
				+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(0.f, 0.f, 4.f, 4.f)
				[
					SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(BRUI::WithA(Th.Accent, 0.16f)).Padding(FMargin(8.f, 2.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							CText(CT(TEXT("MORE")), 10, Th.Accent, TEXT("Bold"), 160)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(6.f, 0.f, 0.f, 0.f)
						[
							SNew(SImage).Image(&FCoreStyle::Get().GetWidgetStyle<FComboButtonStyle>("ComboButton").DownArrowImage)
							.ColorAndOpacity(Th.Accent)
						]
					]
				]
			]
		];
}

bool SBRMenu::ScrollTargetsBy(int32 Dir)
{
	bool bAny = false;
	for (const TWeakPtr<SScrollBox>& Wk : ScrollTargets)
	{
		const TSharedPtr<SScrollBox> P = Wk.Pin();
		if (!P.IsValid()) { continue; }
		bAny = true;
		const float Off = P->GetScrollOffset(), End = P->GetScrollOffsetOfEnd();
		if (Dir > 0 ? Off < End - 1.f : Off > 1.f)
		{
			P->SetScrollOffset(FMath::Clamp(Off + Dir * 260.f, 0.f, End));
			return true;
		}
	}
	return bAny;
}

void SBRMenu::StartScreenLines(const FString& Key, const TArray<FName>& Lines)
{
	using namespace BRCampScr;
	if (Key == LinesKey) { return; }
	LinesKey = Key;
	if (UBRCampaignUi* C = Camp()) { if (Lines.Num() > 0) { C->PlayLines(Lines, true); } }
}

void SBRMenu::StopScreenLines()
{
	using namespace BRCampScr;
	if (LinesKey.IsEmpty()) { return; }
	LinesKey.Reset();
	if (UBRCampaignUi* C = Camp()) { C->StopLines(); }
}

void SBRMenu::OpenBriefing(FName MissionId, bool bPush)
{
	using namespace BRCampScr;
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!C || !F) { return; }
	C->BriefingMission = MissionId;
	if (bPush) { F->Push(EBRScreen::Briefing); } else { F->Open(EBRScreen::Briefing); }
}

void SBRMenu::OpenCampaignRoot()
{
	using namespace BRCampScr;
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!F) { return; }
	if (C) { C->bCampaignRoot = true; }
	F->Open(EBRScreen::Campaign);
}

void SBRMenu::Confirm(const FText& Title, const FText& Body, const FText& OkLabel, TFunction<void()> OnOk, bool bDanger)
{
	using namespace BRCampScr;
	Conf.bOpen = true;
	Conf.Title = Title;
	Conf.Body = Body;
	Conf.Ok = OkLabel;
	Conf.OnOk = OnOk;
	Conf.bDanger = bDanger;
	Conf.On = Screen;
	ShowScreen(Screen, false);
}

void SBRMenu::BuildConfirm()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(CT(TEXT("Confirm")), !Conf.bDanger)];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 10.f)[CText(Conf.Title, 26, Th.Text, TEXT("Bold"), 20, true)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 22.f)[CPara(Conf.Body, 15, Th.Dim)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[Button(0, Conf.Ok, [this]()
	{
		TFunction<void()> Fn = Conf.OnOk;
		Conf.bOpen = false;
		Conf.OnOk = nullptr;
		if (Fn) { Fn(); }
		if (Screen == Conf.On && !Conf.bOpen) { ShowScreen(Screen, false); }
	}, !Conf.bDanger, Conf.bDanger)];
	WantFocus = Nav.Num();
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Cancel")), [this]() { Conf.bOpen = false; ShowScreen(Screen, false); })];
	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)[SNew(SBox).WidthOverride(620.f)[Panel(V, 36.f, 30.f)]]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 38.f))[CText(CT(TEXT("Up / Down  Navigate      Enter  Select      Esc  Cancel")), 12, Th.Dim, TEXT("Regular"), 60)];
	SetContent(Body, CScrim(0.72f));
}

bool SBRMenu::HandleCampaignKey(const FKey& K)
{
	using namespace BRCampScr;
	const bool bEsc = K == EKeys::Escape || K == EKeys::Gamepad_Special_Right || K == EKeys::Gamepad_FaceButton_Right;
	const bool bEnter = K == EKeys::Enter || K == EKeys::Gamepad_FaceButton_Bottom;
	if (Conf.bOpen && Conf.On == Screen)
	{
		if (bEsc) { Conf.bOpen = false; Conf.OnOk = nullptr; ShowScreen(Screen, false); return true; }
		return false;
	}
	// W13 UI overflow fix: PgUp / PgDn (and the right stick) scroll the screen's text / lists; the mouse wheel scrolls under the pointer
	if (K == EKeys::PageDown || K == EKeys::PageUp || K == EKeys::Gamepad_RightStick_Down || K == EKeys::Gamepad_RightStick_Up)
	{
		if (ScrollTargets.Num() > 0) { ScrollTargetsBy(K == EKeys::PageDown || K == EKeys::Gamepad_RightStick_Down ? 1 : -1); return true; }
	}
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!C || !F) { return false; }
	const bool bLineScreen = Screen == EBRScreen::Briefing || Screen == EBRScreen::Debrief || Screen == EBRScreen::Ending || (Screen == EBRScreen::Campaign && CampView == ECampView::Prologue);
	if (bEnter && bLineScreen && !LinesKey.IsEmpty() && C->LinesBusy())
	{
		C->SkipLine();   // Enter skips the voiced line; the next Enter acts on the focused row once the lines are done
		return true;
	}
	if (!bEsc) { return false; }
	switch (Screen)
	{
	case EBRScreen::Campaign:
		if (CampView == ECampView::Prologue) { CampView = ECampView::Normal; StopScreenLines(); ShowScreen(EBRScreen::Campaign, true); return true; }
		if (C->bCampaignRoot) { C->bCampaignRoot = false; F->GoMainMenu(); return true; }
		return false;
	case EBRScreen::Debrief:
	case EBRScreen::MissionFailed:
		OpenCampaignRoot();
		return true;
	case EBRScreen::Ending:
		if (CampView == ECampView::Credits) { CampView = ECampView::Normal; ShowScreen(EBRScreen::Ending, true); return true; }
		OpenCampaignRoot();
		return true;
	default:
		return false;
	}
}

TSharedRef<SWidget> SBRMenu::Transcript(bool bLarge, bool bNoNews)
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	TWeakObjectPtr<UBRGameFlowSubsystem> WF = Owner;
	auto Sub = [WF, bNoNews](FBRSubtitle& S) -> bool
	{
		UBRCampaignUi* C = WF.IsValid() ? UBRCampaignUi::Get(WF.Get()) : nullptr;
		return C && C->Subtitle(S) && !(bNoNews && S.Channel == FBRSubtitle::EChannel::News);   // the news panel already shows ANN lines
	};
	auto On = [WF]() -> bool
	{
		UBRCampaignUi* C = WF.IsValid() ? UBRCampaignUi::Get(WF.Get()) : nullptr;
		return C && C->SubtitlesOn();
	};
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
		[
			SNew(STextBlock).Font(BRUI::Font(TEXT("Bold"), 10, 160)).ColorAndOpacity(Th.Dim)
			.Text_Lambda([Sub]() { FBRSubtitle S; return Sub(S) ? FText::FromString(UBRCampaignUi::ChannelTag(S.Channel).IsEmpty() ? FString(TEXT("VOICE")) : UBRCampaignUi::ChannelTag(S.Channel)) : FText::FromString(TEXT("TRANSCRIPT")); })
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SNew(STextBlock).Font(BRUI::Font(TEXT("Bold"), 12, 160))
			.Text_Lambda([Sub]()
			{
				FBRSubtitle S;
				if (!Sub(S)) { return FText::GetEmpty(); }
				FString N = S.SpeakerName.ToString().ToUpper();
				const FString Cs = S.Callsign.ToString().ToUpper();
				if (!Cs.IsEmpty() && Cs != UBRCampaignUi::ChannelTag(S.Channel)) { N += TEXT("   ") + Cs; }
				return FText::FromString(N);
			})
			.ColorAndOpacity_Lambda([Sub, WF]()
			{
				FBRSubtitle S;
				UBRCampaignUi* C = WF.IsValid() ? UBRCampaignUi::Get(WF.Get()) : nullptr;
				return FSlateColor(Sub(S) && C ? C->SpeakerColor(S) : BRUI::Get().Dim);
			})
		]
	];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 8.f)
	[
		SNew(SBox).MinDesiredHeight(bLarge ? 56.f : 46.f)
		[
			SNew(STextBlock).Font(BRUI::Font(TEXT("Regular"), bLarge ? 17 : 15)).AutoWrapText(true).LineHeightPercentage(1.2f)
			.Text_Lambda([Sub, On]()
			{
				FBRSubtitle S;
				if (!Sub(S)) { return FText::FromString(TEXT("No transmission.")); }
				if (!On()) { return FText::FromString(TEXT("(subtitles are off)")); }
				return S.Text;
			})
			.ColorAndOpacity_Lambda([Sub]() { FBRSubtitle S; return FSlateColor(Sub(S) ? BRUI::Get().Text : BRUI::WithA(BRUI::Get().Dim, 0.6f)); })
		]
	];
	V->AddSlot().AutoHeight()
	[
		SNew(SBox).HeightOverride(2.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(TAttribute<float>::CreateLambda([Sub]() { FBRSubtitle S; return Sub(S) ? FMath::Clamp(S.Progress, 0.001f, 1.f) : 0.001f; }))
			[
				SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Th.Accent)
			]
			+ SHorizontalBox::Slot().FillWidth(TAttribute<float>::CreateLambda([Sub]() { FBRSubtitle S; return Sub(S) ? FMath::Clamp(1.f - S.Progress, 0.001f, 1.f) : 1.f; }))
			[
				SNew(SImage).Image(BRUI::White()).ColorAndOpacity(BRUI::WithA(FLinearColor::White, 0.10f))
			]
		]
	];
	return V;
}

// ─── Campaign ───────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildCampaign()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!C || !F)
	{
		SetContent(Frame(CT(TEXT("Campaign")), Wrapped(CT(TEXT("The campaign is not available.")), 15, Th.Dim), CT(TEXT("Esc  Back"))), CScrim(0.58f));
		return;
	}
	// a new campaign opens on the prologue (ANN cold open), once
	if (CampView == ECampView::Normal && !C->HasProgress() && !C->bPrologueShown)
	{
		TArray<FName> PL;
		FText PT;
		C->bPrologueShown = true;
		if (C->Prologue(PL, PT)) { CampView = ECampView::Prologue; }
	}
	if (CampView == ECampView::Prologue) { BuildPrologue(); return; }

	C->Chapters(CampChapters);
	if (!CampChapters.IsValidIndex(SelChapter))
	{
		const FName Cont = C->ContinueMission();
		SelChapter = 0;
		for (int32 I = 0; I < CampChapters.Num(); ++I) { if (CampChapters[I].Id == Cont) { SelChapter = I; } }
	}

	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	SAssignNew(ListScroll, SScrollBox).ScrollBarVisibility(EVisibility::Collapsed) + SScrollBox::Slot()[List];
	int32 LastAct = -1;
	for (int32 I = 0; I < CampChapters.Num(); ++I)
	{
		const FBRCampaignChapterInfo& Ch = CampChapters[I];
		if (Ch.Act != LastAct)
		{
			LastAct = Ch.Act;
			const FText ActT = Ch.ActTitle.IsEmpty() ? CT(FString::Printf(TEXT("Act %s"), *ActRoman(Ch.Act))) : Ch.ActTitle;
			List->AddSlot().AutoHeight().Padding(16.f, I == 0 ? 0.f : 14.f, 0.f, 4.f)[Caption(ActT)];
		}
		const FText Label = CT(FString::Printf(TEXT("%d    %s"), Ch.Index > 0 ? Ch.Index : I + 1, *Ch.Title.ToString()));
		FString Val = Ch.bCompleted ? (Ch.BestGrade.IsEmpty() ? FString(TEXT("Done")) : FString::Printf(TEXT("Grade %s"), *Ch.BestGrade)) : (Ch.bUnlocked ? FString(TEXT("New")) : FString(TEXT("Locked")));
		const FName Id = Ch.Id;
		const bool bUnlocked = Ch.bUnlocked;
		TSharedRef<SBRRow> R = NewRow(0, SBRRow::EKind::Button, Label, CT(Val), [this, Id, bUnlocked]()
		{
			if (bUnlocked) { OpenBriefing(Id, true); }
			else if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Toast(CT(TEXT("Locked: complete the previous mission first")), 2.5f); }
		}, nullptr, false, false, true, I, ListScroll, false, 15);
		R->SetSelected(I == SelChapter);
		List->AddSlot().AutoHeight()[R];
	}
	if (CampChapters.Num() == 0) { List->AddSlot().AutoHeight().Padding(16.f, 0.f)[Wrapped(CT(TEXT("No missions are installed yet.")), 14, Th.Dim)]; }

	// actions (tags 100+)
	const FName Cont = C->ContinueMission();
	const bool bProgress = C->HasProgress();
	TSharedRef<SVerticalBox> Act = SNew(SVerticalBox);
	WantFocus = Nav.Num();
	Act->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[NewRow(0, SBRRow::EKind::Button, CT(bProgress ? TEXT("Continue") : TEXT("Start campaign")), C->MissionTitle(Cont),
		[this, Cont]() { if (!Cont.IsNone()) { OpenBriefing(Cont, true); } }, nullptr, true, false, TAttribute<bool>(!Cont.IsNone()), 100)];
	TArray<FBRCodexEntry> Cx;
	C->Codex(Cx);
	int32 Un = 0;
	for (const FBRCodexEntry& E : Cx) { Un += E.bUnlocked ? 1 : 0; }
	Act->AddSlot().AutoHeight()[NewRow(0, SBRRow::EKind::Button, CT(TEXT("Intel files")), CT(FString::Printf(TEXT("%d / %d"), Un, Cx.Num())),
		[this]() { if (UBRCampaignUi* Cu = Camp()) { Cu->CodexFocus = NAME_None; } if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Push(EBRScreen::Codex); } }, nullptr, false, false, true, 101)];
	Act->AddSlot().AutoHeight()[NewRow(0, SBRRow::EKind::Button, CT(TEXT("New campaign")), FText::GetEmpty(), [this]()
	{
		Confirm(CT(TEXT("Start a new campaign?")), CT(TEXT("This erases your progress: every mission result, the flags of your choices, the intel files and the ending. The difficulty is kept.")),
		        CT(TEXT("Erase and start over")), [this]()
		{
			if (UBRCampaignUi* Cu = Camp())
			{
				Cu->NewCampaign();
				Cu->bPrologueShown = false;
			}
			SelChapter = -1;
			CampView = ECampView::Normal;
		}, true);
	}, nullptr, false, true, true, 102)];

	TSharedRef<SVerticalBox> Left = SNew(SVerticalBox);
	Left->AddSlot().AutoHeight().Padding(16.f, 0.f, 16.f, 0.f)[Caption(CT(TEXT("Campaign")), true)];
	Left->AddSlot().AutoHeight().Padding(16.f, 4.f, 16.f, 0.f)[CText(CT(C->Title().ToString().ToUpper()), 46, Th.Text, TEXT("Bold"), 260)];
	Left->AddSlot().AutoHeight().Padding(16.f, 2.f, 16.f, 14.f)[CText(C->Tagline(), 14, Th.Dim, TEXT("Italic"), 20, true)];
	Left->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[CLine(Th.Line)];
	Left->AddSlot().FillHeight(1.f)[ListScroll.ToSharedRef()];
	Left->AddSlot().AutoHeight().Padding(0.f, 10.f, 0.f, 10.f)[CLine(Th.Line)];
	Left->AddSlot().AutoHeight()[Act];

	Detail = SNew(SBox);
	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(500.f)[Panel(Left, 0.f, 18.f)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[Detail.ToSharedRef()];
	Col0Count = CountCol(0);
	BuildCampaignDetail();
	SetContent(Frame(CT(TEXT("Campaign")), Body, CT(TEXT("Up / Down  Navigate      Tab  Switch column      Left / Right  Change      Enter  Select      Esc  Back"))), CScrim(0.6f));
}

void SBRMenu::BuildCampaignDetail()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	if (!C || !Detail.IsValid()) { return; }
	TSharedRef<SVerticalBox> Right = SNew(SVerticalBox);

	// ending recap once the campaign is finished
	FBREndingInfo E;
	if (C->Ending(E))
	{
		TSharedRef<SVerticalBox> EV = SNew(SVerticalBox);
		EV->AddSlot().AutoHeight()[Caption(CT(TEXT("Campaign complete")), true)];
		EV->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 6.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[CText(CT(E.Title.ToString().ToUpper()), 26, Th.Accent, TEXT("Bold"), 160)]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(240.f)[Button(1, CT(TEXT("View ending")), [this]()
			{
				if (UBRCampaignUi* Cu = Camp()) { Cu->bEndingFromDebrief = false; }
				if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Push(EBRScreen::Ending); }
			}, false, false, true, 300)]]
		];
		EV->AddSlot().AutoHeight()[CPara(CT(Excerpt(E.Text.ToString(), 230)), 14, Th.Dim)];
		Right->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 14.f)[Panel(EV, 30.f, 18.f)];
	}

	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	if (!CampChapters.IsValidIndex(SelChapter))
	{
		V->AddSlot().AutoHeight()[Wrapped(CT(TEXT("Missions appear here once the campaign data is installed.")), 15, Th.Dim)];
	}
	else
	{
		const FBRCampaignChapterInfo Ch = CampChapters[SelChapter];
		FBRBriefingInfo B;
		const bool bB = C->Briefing(Ch.Id, B);
		const FString ActT = Ch.ActTitle.IsEmpty() ? FString::Printf(TEXT("Act %s"), *ActRoman(Ch.Act)) : Ch.ActTitle.ToString();
		V->AddSlot().AutoHeight()[Caption(CT(FString::Printf(TEXT("%s   ·   Mission %d"), *ActT, Ch.Index > 0 ? Ch.Index : SelChapter + 1)), true)];
		V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 2.f)[CText(Ch.Title, 40, Ch.bUnlocked ? Th.Text : BRUI::WithA(Th.Text, 0.6f), TEXT("Bold"), 20)];
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 16.f)[CText(Ch.Subtitle.IsEmpty() && bB ? B.Subtitle : Ch.Subtitle, 16, Th.Dim)];
		TSharedRef<SVerticalBox> Facts = SNew(SVerticalBox);
		auto Fact = [&](const TCHAR* K, const FText& Vv, const FLinearColor& VC) { if (!Vv.IsEmpty()) { Facts->AddSlot().AutoHeight().Padding(0.f, 3.f)[KV(CT(K), Vv, VC)]; } };
		Fact(TEXT("Date"), !Ch.Date.IsEmpty() ? Ch.Date : B.Date, Th.Text);
		Fact(TEXT("Location"), bB ? B.Location : FText::GetEmpty(), Th.Text);
		const FString St = Ch.bCompleted ? TEXT("Completed") : (Ch.bUnlocked ? TEXT("Ready") : TEXT("Locked"));
		Fact(TEXT("Status"), CT(St), Ch.bCompleted ? Th.Good : (Ch.bUnlocked ? Th.Accent : Th.Dim));
		if (Ch.bCompleted)
		{
			Fact(TEXT("Best grade"), CT(Ch.BestGrade.IsEmpty() ? FString(TEXT("-")) : Ch.BestGrade), UBRCampaignUi::GradeColor(Ch.BestGrade));
			Fact(TEXT("Best score"), CT(Thousands(Ch.BestScore)), Th.Text);
		}
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 120.f, 16.f)[Facts];
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[CLine(Th.Line)];
		if (Ch.bUnlocked && bB)
		{
			// the whole situation (short) or its first paragraph, then the objectives: the briefing in brief
			TSharedRef<SScrollBox> Sc = SNew(SScrollBox);
			const FString Sum = B.Summary.ToString();
			Sc->AddSlot().Padding(0.f, 6.f, 0.f, 6.f)[Caption(CT(TEXT("Situation")))];
			Sc->AddSlot()[CPara(CT(Sum.Len() <= 700 ? Sum.TrimStartAndEnd() : Excerpt(Sum, 600)), 15, FMath::Lerp(Th.Dim, Th.Text, 0.55f))];
			if (B.Objectives.Num() > 0)
			{
				Sc->AddSlot().Padding(0.f, 16.f, 0.f, 6.f)[Caption(CT(TEXT("Objectives")))];
				for (const FText& O : B.Objectives)
				{
					Sc->AddSlot().Padding(0.f, 2.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(2.f, 7.f, 12.f, 0.f)[SNew(SBox).WidthOverride(6.f).HeightOverride(6.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Th.Accent)]]
						+ SHorizontalBox::Slot().FillWidth(1.f)[CPara(O, 14, Th.Text)]
					];
				}
			}
			ScrollTargets.Reset();   // rebuilt on every chapter selection
			V->AddSlot().FillHeight(1.f)[Scrolled(Sc)];
		}
		else
		{
			if (!Ch.bUnlocked)
			{
				const FString Prev = SelChapter > 0 ? CampChapters[SelChapter - 1].Title.ToString() : FString(TEXT("the previous mission"));
				V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[CPara(CT(FString::Printf(TEXT("Classified. Complete \"%s\" to open this file."), *Prev)), 15, Th.Dim)];
			}
			V->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
		}
		const FName Id = Ch.Id;
		V->AddSlot().AutoHeight()[Button(1, CT(TEXT("Open briefing")), [this, Id]() { OpenBriefing(Id, true); }, true, false, TAttribute<bool>(Ch.bUnlocked), 200)];
	}
	Right->AddSlot().FillHeight(1.f)[Panel(V, 30.f, 24.f)];

	// difficulty
	TSharedRef<SVerticalBox> D = SNew(SVerticalBox);
	D->AddSlot().AutoHeight()[Selector(1, CT(TEXT("Difficulty")),
		TAttribute<FText>::CreateLambda([this]() { UBRCampaignUi* Cu = Camp(); return Cu ? UBRCampaignUi::DifficultyName(Cu->Difficulty()) : FText::GetEmpty(); }),
		[this](int32 Dir) { if (UBRCampaignUi* Cu = Camp()) { int32 I = static_cast<int32>(Cu->Difficulty()); I = ((I + Dir) % 3 + 3) % 3; Cu->SetDifficulty(static_cast<EBRDifficulty>(I)); } }, true, 201)];
	D->AddSlot().AutoHeight().Padding(16.f, 2.f, 16.f, 0.f)
	[
		SNew(STextBlock).Font(BRUI::Font(TEXT("Regular"), 12)).ColorAndOpacity(Th.Dim).AutoWrapText(true)
		.Text_Lambda([this]() { UBRCampaignUi* Cu = Camp(); return Cu ? UBRCampaignUi::DifficultyHelp(Cu->Difficulty()) : FText::GetEmpty(); })
	];
	Right->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Panel(D, 14.f, 12.f, false)];
	Detail->SetContent(Right);
}

void SBRMenu::BuildPrologue()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	TArray<FName> Lines;
	FText Text;
	if (C) { C->Prologue(Lines, Text); }
	StartScreenLines(TEXT("prologue"), Lines);
	TWeakObjectPtr<UBRGameFlowSubsystem> WF = Owner;
	auto Quote = [WF]() -> FText
	{
		UBRCampaignUi* Cu = WF.IsValid() ? UBRCampaignUi::Get(WF.Get()) : nullptr;
		FBRSubtitle S;
		return Cu && Cu->SubtitlesOn() && Cu->Subtitle(S) ? FText::FromString(FString::Printf(TEXT("“%s”"), *S.Text.ToString())) : FText::GetEmpty();
	};
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[BRCampUI::NewsPanel(CT(TEXT("Thirty days to the vote: Varga pledges to end emergency powers")),
		TEXT("VARGA DRAWS 40,000 IN HALDEN   •   ISD DEPUTY DIRECTOR MORROW: THREATS AGAINST CANDIDATES 'HIGHEST IN A DECADE'   •   ACTING PRESIDENT HALE WILL NOT STAND   •   WEATHER: CLEAR OVER THE RIDGELINE"),
		Quote, 440.f, TEXT("Halden  ·  30 days to the election"))];
	TSharedRef<SVerticalBox> Pv = SNew(SVerticalBox);
	Pv->AddSlot().AutoHeight()[Caption(CT(TEXT("Prologue")), true)];
	{
		TSharedRef<SScrollBox> Ps = SNew(SScrollBox);
		Ps->AddSlot()[CPara(Text, 15, FMath::Lerp(Th.Dim, Th.Text, 0.6f))];
		Pv->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[SNew(SBox).MaxDesiredHeight(230.f)[Scrolled(Ps)]];
	}
	V->AddSlot().AutoHeight().Padding(0.f, 18.f, 0.f, 0.f)[Panel(Pv, 30.f, 20.f)];
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f)[SNew(SSpacer)]
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(360.f)[Button(0, CT(TEXT("Continue")), [this]()
		{
			CampView = ECampView::Normal;
			StopScreenLines();
			ShowScreen(EBRScreen::Campaign, true);
		}, true)]]
	];
	TSharedRef<SWidget> Body = SNew(SOverlay) + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Top)[SNew(SBox).WidthOverride(1180.f)[V]];
	SetContent(Frame(CT(TEXT("Campaign  /  Prologue")), Body, CT(TEXT("Enter  Skip line      Esc  Skip the prologue"))), CScrim(0.72f));
}

// ─── Briefing ───────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildBriefing()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	FBRBriefingInfo B;
	FName Id = C ? C->BriefingMission : NAME_None;
	if (C && Id.IsNone()) { Id = C->ContinueMission(); C->BriefingMission = Id; }
	if (!C || !C->Briefing(Id, B))
	{
		SetContent(Frame(CT(TEXT("Briefing")), Wrapped(CT(FString::Printf(TEXT("No briefing for mission \"%s\" yet."), *Id.ToString())), 15, Th.Dim), CT(TEXT("Esc  Back"))), CScrim(0.62f));
		return;
	}
	StartScreenLines(TEXT("brief:") + Id.ToString(), B.Lines);
	TArray<FBRCampaignChapterInfo> Chs;
	C->Chapters(Chs);
	FString Head = TEXT("Mission briefing");
	for (const FBRCampaignChapterInfo& Ch : Chs)
	{
		if (Ch.Id == Id) { Head = FString::Printf(TEXT("Mission %d   ·   %s"), Ch.Index, *(Ch.ActTitle.IsEmpty() ? FString::Printf(TEXT("Act %s"), *ActRoman(Ch.Act)) : Ch.ActTitle.ToString())); }
	}

	// dossier (left)
	TSharedRef<SVerticalBox> Dos = SNew(SVerticalBox);
	Dos->AddSlot().AutoHeight()
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[Caption(CT(Head), true)]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[BRCampUI::Tag(TEXT("APS  ·  Candidate Protection  ·  Eyes only"), Th.Danger)]
	];
	Dos->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[CText(B.Title, 44, Th.Text, TEXT("Bold"), 20)];
	Dos->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 14.f)[CText(B.Subtitle, 18, Th.Dim)];
	{
		TSharedRef<SWrapBox> Meta = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(40.f, 8.f));   // wraps a long location
		auto M = [&](const TCHAR* K, const FText& Vv)
		{
			if (Vv.IsEmpty()) { return; }
			Meta->AddSlot()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[Caption(CT(K))]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)[CText(Vv, 15, Th.Text, TEXT("Bold"))]
			];
		};
		M(TEXT("Date"), B.Date);
		M(TEXT("Location"), B.Location);
		Meta->AddSlot()
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[Caption(CT(TEXT("Difficulty")))]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)
			[
				SNew(STextBlock).Font(BRUI::Font(TEXT("Bold"), 15)).ColorAndOpacity(Th.Accent)
				.Text_Lambda([this]() { UBRCampaignUi* Cu = Camp(); return Cu ? UBRCampaignUi::DifficultyName(Cu->Difficulty()) : FText::GetEmpty(); })
			]
		];
		Dos->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 14.f)[Meta];
	}
	Dos->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[CLine(Th.Line)];
	TSharedRef<SScrollBox> Sum = SNew(SScrollBox);
	{
		TArray<FString> Paras;
		B.Summary.ToString().ParseIntoArray(Paras, TEXT("\n\n"), true);
		for (const FString& P : Paras) { Sum->AddSlot().Padding(0.f, 0.f, 0.f, 12.f)[CPara(CT(P.TrimStartAndEnd()), 16, FMath::Lerp(Th.Dim, Th.Text, 0.7f))]; }
		if (B.Objectives.Num() > 0)
		{
			Sum->AddSlot().Padding(0.f, 8.f, 0.f, 8.f)[Caption(CT(TEXT("Objectives")), true)];
			for (const FText& O : B.Objectives)
			{
				Sum->AddSlot().Padding(0.f, 3.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(2.f, 5.f, 14.f, 0.f)
					[
						SNew(SBox).WidthOverride(10.f).HeightOverride(10.f)[SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(Th.Accent).Padding(1.5f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(FLinearColor(0.01f, 0.012f, 0.016f, 1.f))]]
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)[CPara(O, 15, Th.Text)]
				];
			}
		}
	}
	Dos->AddSlot().FillHeight(1.f)[Scrolled(Sum)];

	// right column: situation facts, loadout, intel (SCROLL, any amount); then the transcript and the actions PINNED at the bottom
	// (W13 UI overflow fix: MISSIONS-B's 3-gun loadout + 6 facts + 2 intel cards pushed Begin below the screen at 1600x900)
	TSharedRef<SVerticalBox> R = SNew(SVerticalBox);
	TSharedRef<SVerticalBox> RInfo = SNew(SVerticalBox);
	TSharedRef<SScrollBox> RScroll = SNew(SScrollBox);
	RScroll->AddSlot()[RInfo];
	if (B.Facts.Num() > 0)
	{
		TSharedRef<SVerticalBox> Fv = SNew(SVerticalBox);
		Fv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[Caption(CT(TEXT("Situation")), true)];
		for (const FBRHudLine& L : B.Facts) { Fv->AddSlot().AutoHeight().Padding(0.f, 3.f)[FactRow(L.Label, L.Value)]; }
		RInfo->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Panel(Fv, 24.f, 16.f)];
	}
	{
		TSharedRef<SVerticalBox> Lv = SNew(SVerticalBox);
		Lv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[Caption(CT(TEXT("Issued loadout")), true)];
		Lv->AddSlot().AutoHeight()[CPara(B.LoadoutText.IsEmpty() ? CT(TEXT("Your current loadout.")) : B.LoadoutText, 15, Th.Text)];
		Lv->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[CText(CT(B.bLoadoutLocked ? TEXT("Issued by the detail for this mission.") : TEXT("You may change it in the Loadout screen.")), 12, Th.Dim)];
		RInfo->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Panel(Lv, 24.f, 16.f)];
	}
	if (B.Intel.Num() > 0)
	{
		TSharedRef<SVerticalBox> Iv = SNew(SVerticalBox);
		Iv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Caption(CT(FString::Printf(TEXT("Attached intel (%d)"), B.Intel.Num())), true)];
		for (int32 I = 0; I < B.Intel.Num(); ++I)
		{
			const FBRCodexEntry& E = B.Intel[I];
			Iv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
			[
				SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.045f)).Padding(FMargin(14.f, 10.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()[Caption(E.Category)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 3.f)[CText(E.Title, 15, Th.Text, TEXT("Bold"))]
					+ SVerticalBox::Slot().AutoHeight()[CPara(CT(Excerpt(E.Body.ToString(), 120)), 12, Th.Dim)]
				]
			];
		}
		RInfo->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Panel(Iv, 24.f, 16.f)];
	}
	R->AddSlot().FillHeight(1.f).Padding(0.f, 0.f, 0.f, 10.f)[Scrolled(RScroll)];
	{
		TSharedRef<SVerticalBox> Tv = SNew(SVerticalBox);
		Tv->AddSlot().AutoHeight()[Transcript(false)];
		R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Panel(Tv, 24.f, 12.f, false)];
	}
	R->AddSlot().AutoHeight()[Selector(0, CT(TEXT("Difficulty")),
		TAttribute<FText>::CreateLambda([this]() { UBRCampaignUi* Cu = Camp(); return Cu ? UBRCampaignUi::DifficultyName(Cu->Difficulty()) : FText::GetEmpty(); }),
		[this](int32 Dir) { if (UBRCampaignUi* Cu = Camp()) { int32 I = static_cast<int32>(Cu->Difficulty()); I = ((I + Dir) % 3 + 3) % 3; Cu->SetDifficulty(static_cast<EBRDifficulty>(I)); } })];
	WantFocus = Nav.Num();
	R->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 6.f)[NewRow(0, SBRRow::EKind::Button, CT(TEXT("Begin mission")),
		TAttribute<FText>::CreateLambda([this]() { UBRCampaignUi* Cu = Camp(); return Cu && !LinesKey.IsEmpty() && Cu->LinesBusy() ? CT(TEXT("Enter skips the line")) : FText::GetEmpty(); }),
		[this, Id, F]()
		{
			UBRCampaignUi* Cu = Camp();
			if (!Cu || !F) { return; }
			StopScreenLines();
			if (Cu->BeginMission(Id)) { F->CloseMenu(); }
			else { F->Toast(CT(TEXT("This mission could not be started")), 3.f); }
		}, nullptr, true)];
	R->AddSlot().AutoHeight()[Button(0, CT(TEXT("Intel files")), [this, B]()
	{
		if (UBRCampaignUi* Cu = Camp()) { Cu->CodexFocus = B.Intel.Num() > 0 ? B.Intel[0].Id : NAME_None; }
		if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Push(EBRScreen::Codex); }
	})];
	R->AddSlot().AutoHeight()[Button(0, CT(TEXT("Back")), [this]() { if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Back(); } })];

	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.5f)[Panel(Dos, 36.f, 28.f)]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[R];
	SetContent(Frame(CT(TEXT("Campaign  /  Briefing")), Body, CT(TEXT("Up / Down  Navigate      Left / Right  Difficulty      PgUp / PgDn or wheel  Scroll      Enter  Begin / skip line      Esc  Back"))), CScrim(0.66f));
}

// ─── Debrief ────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCampScr
{
void AddRulingRows(const TSharedRef<SVerticalBox>& S, const TArray<FBRJudgmentEvent>& Rs, const FText& Empty)
{
	const BRUI::FTheme& Th = BRUI::Get();
	if (Rs.Num() == 0) { S->AddSlot().AutoHeight()[CText(Empty, 14, Th.Dim)]; }
	for (const FBRJudgmentEvent& E : Rs)
	{
		const FLinearColor C = UBRCampaignUi::RulingColor(E.Ruling);
		FString Who = E.ActorName.IsEmpty() ? E.Actor.ToString() : E.ActorName.ToString();
		if (E.bThrough) { Who += TEXT("  (through)"); }
		S->AddSlot().AutoHeight().Padding(0.f, 3.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(70.f)[CText(CT(Clock(E.MissionTimeS)), 13, Th.Dim)]]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)[SNew(STextBlock).Text(CT(Who)).Font(BRUI::Font(TEXT("Regular"), 13)).ColorAndOpacity(Th.Text).OverflowPolicy(ETextOverflowPolicy::Ellipsis)]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(150.f)[CText(UBRCampaignUi::RulingText(E.Ruling), 12, C, TEXT("Bold"), 60)]]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(60.f)[SNew(STextBlock).Text(CT(Pts(E.Points))).Font(BRUI::Font(TEXT("Bold"), 13)).ColorAndOpacity(C).Justification(ETextJustify::Right)]]
		];
	}
}

TSharedRef<SScrollBox> RulingsList(const TArray<FBRJudgmentEvent>& Rs, const FText& Empty)
{
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	AddRulingRows(V, Rs, Empty);
	TSharedRef<SScrollBox> S = SNew(SScrollBox);
	S->AddSlot()[V];
	return S;
}

/** Label / value row whose value wraps (long briefing facts in the narrow right column). */
TSharedRef<SWidget> FactRow(const FText& K, const FText& V)
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0.f, 0.f, 14.f, 0.f)
		[
			SNew(SBox).MaxDesiredWidth(190.f)[SNew(STextBlock).Text(K).Font(BRUI::Font(TEXT("Regular"), 14)).ColorAndOpacity(Th.Dim).AutoWrapText(true)]
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Top)
		[
			SNew(STextBlock).Text(V).Font(BRUI::Font(TEXT("Bold"), 14)).ColorAndOpacity(Th.Text).AutoWrapText(true).Justification(ETextJustify::Right)
		];
}

TSharedRef<SWidget> IntelChips(const TArray<FBRCodexEntry>& Es)
{
	const BRUI::FTheme& Th = BRUI::Get();
	TSharedRef<SWrapBox> W = SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 8.f));
	for (const FBRCodexEntry& E : Es)
	{
		W->AddSlot()
		[
			SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.06f)).Padding(FMargin(12.f, 7.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[CText(CT(E.Category.ToString().ToUpper()), 9, Th.Accent, TEXT("Bold"), 200)]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)[CText(E.Title, 13, Th.Text, TEXT("Bold"))]
			]
		];
	}
	return W;
}
}

void SBRMenu::BuildDebrief()
{
	using namespace BRCampScr;
	if (UBRGameFlowSubsystem* Fh = Owner.Get(); Fh && Fh->GetHud()) { Fh->GetHud()->Toasts.Reset(); }   // no play-time toast over the report header
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!C || !F) { return; }
	const FBRDebriefInfo D = C->Debrief();
	TArray<FName> Lines = D.NewsLines;
	Lines.Append(D.VoiceLines);
	StartScreenLines(FString::Printf(TEXT("debrief:%s:%d"), *D.MissionId.ToString(), D.Score), Lines);
	TWeakObjectPtr<UBRGameFlowSubsystem> WF = Owner;
	auto Quote = [WF]() -> FText
	{
		UBRCampaignUi* Cu = WF.IsValid() ? UBRCampaignUi::Get(WF.Get()) : nullptr;
		FBRSubtitle S;
		if (!Cu || !Cu->SubtitlesOn() || !Cu->Subtitle(S) || S.Channel != FBRSubtitle::EChannel::News) { return FText::GetEmpty(); }
		return FText::FromString(FString::Printf(TEXT("“%s”"), *S.Text.ToString()));
	};

	// left: ANN interlude (fixed), then the after-action story + unlocked intel in ONE scroll (W13 UI overflow fix), transcript pinned
	TSharedRef<SVerticalBox> L = SNew(SVerticalBox);
	if (!D.NewsHeadline.IsEmpty() || D.NewsLines.Num() > 0)
	{
		L->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 14.f)[BRCampUI::NewsPanel(D.NewsHeadline.IsEmpty() ? D.Title : D.NewsHeadline, D.NewsTicker.ToString(), Quote, 330.f)];
	}
	{
		TSharedRef<SVerticalBox> Sv = SNew(SVerticalBox);
		Sv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Caption(CT(TEXT("After-action report")), true)];
		TSharedRef<SVerticalBox> St = SNew(SVerticalBox);
		TArray<FString> Paras;
		D.StoryText.ToString().ParseIntoArray(Paras, TEXT("\n\n"), true);
		for (const FString& P : Paras) { St->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[CPara(CT(P.TrimStartAndEnd()), 15, FMath::Lerp(Th.Dim, Th.Text, 0.7f))]; }
		if (D.Unlocked.Num() > 0)
		{
			St->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 8.f)[Caption(CT(FString::Printf(TEXT("Intel unlocked (%d)"), D.Unlocked.Num())), true)];
			St->AddSlot().AutoHeight()[IntelChips(D.Unlocked)];
		}
		TSharedRef<SScrollBox> Sc = SNew(SScrollBox);
		Sc->AddSlot()[St];
		Sv->AddSlot().FillHeight(1.f)[Scrolled(Sc)];
		Sv->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Transcript(false, true)];
		L->AddSlot().FillHeight(1.f)[Panel(Sv, 28.f, 18.f, false)];
	}

	// right: grade + score (fixed), breakdown + rulings in ONE scroll, actions pinned
	TSharedRef<SVerticalBox> R = SNew(SVerticalBox);
	{
		TSharedRef<SVerticalBox> Hv = SNew(SVerticalBox);
		Hv->AddSlot().AutoHeight()[Caption(CT(TEXT("Mission complete")), true)];
		Hv->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 6.f)[CText(D.Title, 26, Th.Text, TEXT("Bold"), 20)];
		TSharedRef<SHorizontalBox> Scr = SNew(SHorizontalBox);
		Scr->AddSlot().AutoWidth().VAlign(VAlign_Center)[CText(CT(Thousands(D.Score)), 44, Th.Accent, TEXT("Bold"), 10)];
		Scr->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(10.f, 14.f, 0.f, 0.f)[CText(CT(TEXT("points")), 14, Th.Dim)];
		if (D.bNewBest) { Scr->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(16.f, 8.f, 0.f, 0.f)[BRCampUI::Tag(TEXT("New best"), Th.Accent, true)]; }
		Hv->AddSlot().AutoHeight()[Scr];
		TSharedRef<SHorizontalBox> Gh = SNew(SHorizontalBox);
		Gh->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 22.f, 0.f)[BRCampUI::GradeBadge(D.Grade, 104.f)];
		Gh->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[Hv];
		R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Panel(Gh, 24.f, 16.f)];
	}
	{
		TSharedRef<SVerticalBox> Bv = SNew(SVerticalBox);
		if (D.Lines.Num() > 0)
		{
			Bv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[Caption(CT(TEXT("Breakdown")))];
			for (const FBRHudLine& Ln : D.Lines) { Bv->AddSlot().AutoHeight().Padding(0.f, 2.f)[KV(Ln.Label, Ln.Value, Ln.Color == FLinearColor::White ? Th.Text : Ln.Color)]; }
		}
		Bv->AddSlot().AutoHeight().Padding(0.f, D.Lines.Num() > 0 ? 16.f : 0.f, 0.f, 6.f)[Caption(CT(FString::Printf(TEXT("Use of force  \u00B7  rulings (%d)"), D.Rulings.Num())))];
		AddRulingRows(Bv, D.Rulings, CT(TEXT("No shots hit a person.")));
		TSharedRef<SScrollBox> Rs = SNew(SScrollBox);
		Rs->AddSlot()[Bv];
		R->AddSlot().FillHeight(1.f).Padding(0.f, 0.f, 0.f, 12.f)[Panel(Scrolled(Rs), 24.f, 14.f, false)];
	}
	const FName Mission = D.MissionId;
	const FName Next = D.NextMission;
	WantFocus = Nav.Num();
	if (D.bCampaignComplete)
	{
		R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[Button(0, CT(TEXT("Epilogue")), [this]()
		{
			if (UBRCampaignUi* Cu = Camp()) { Cu->bEndingFromDebrief = true; }
			if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Open(EBRScreen::Ending); }
		}, true)];
	}
	else
	{
		R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[NewRow(0, SBRRow::EKind::Button, CT(TEXT("Next mission")), Next.IsNone() ? FText::GetEmpty() : C->MissionTitle(Next), [this, Next]()
		{
			if (Next.IsNone()) { return; }
			OpenCampaignRoot();
			OpenBriefing(Next, true);
		}, nullptr, true, false, TAttribute<bool>(!Next.IsNone()))];
	}
	R->AddSlot().AutoHeight()[Button(0, CT(TEXT("Replay mission")), [this, Mission]()
	{
		UBRCampaignUi* Cu = Camp();
		UBRGameFlowSubsystem* Fl = Owner.Get();
		if (Cu && Fl && Cu->BeginMission(Mission)) { StopScreenLines(); Fl->CloseMenu(); }
	})];
	R->AddSlot().AutoHeight()[Button(0, CT(TEXT("Campaign")), [this]() { OpenCampaignRoot(); })];

	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.12f)[L]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[R];
	SetContent(Frame(CT(TEXT("Campaign  /  Debrief")), Body, CT(TEXT("Up / Down  Navigate      PgUp / PgDn or wheel  Scroll      Enter  Select / skip line      Esc  Campaign"))), CScrim(0.7f));
}

// ─── Mission failed ─────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildMissionFailed()
{
	using namespace BRCampScr;
	if (UBRGameFlowSubsystem* Fh = Owner.Get(); Fh && Fh->GetHud()) { Fh->GetHud()->Toasts.Reset(); }   // no play-time toast over the report header
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!C || !F) { return; }
	const FBRDebriefInfo D = C->Debrief();
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[CText(CT(TEXT("MISSION FAILED")), 12, Th.Danger, TEXT("Bold"), 380)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[CText(D.Title, 18, Th.Dim, TEXT("Regular"), 40)];
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 18.f)
	[
		SNew(STextBlock).Text(D.FailReason.IsEmpty() ? CT(TEXT("The mission failed.")) : D.FailReason).Font(BRUI::Font(TEXT("Bold"), 40, 10)).ColorAndOpacity(FMath::Lerp(Th.Danger, Th.Text, 0.15f))
		.AutoWrapText(true).LineHeightPercentage(1.05f)
	];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[CLine(Th.Line)];
	V->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 6.f)[Caption(CT(FString::Printf(TEXT("Use of force so far  ·  %d ruling%s"), D.Rulings.Num(), D.Rulings.Num() == 1 ? TEXT("") : TEXT("s"))))];
	V->AddSlot().AutoHeight()[SNew(SBox).MaxDesiredHeight(250.f)[Scrolled(RulingsList(D.Rulings, CT(TEXT("No shots hit a person."))))]];
	V->AddSlot().AutoHeight().Padding(0.f, 22.f, 0.f, 6.f)[Button(0, CT(TEXT("Retry")), [this]()
	{
		UBRCampaignUi* Cu = Camp();
		UBRGameFlowSubsystem* Fl = Owner.Get();
		if (!Cu || !Fl) { return; }
		Cu->RetryMission();
		Fl->CloseMenu();
	}, true)];
	const FName Mission = D.MissionId;
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Briefing")), [this, Mission]() { OpenCampaignRoot(); OpenBriefing(Mission, true); }, false, false, TAttribute<bool>(!Mission.IsNone()))];
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Campaign")), [this]() { OpenCampaignRoot(); })];
	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(820.f)
			[
				SNew(SOverlay)
				+ SOverlay::Slot()[SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(Th.Panel).Padding(FMargin(44.f, 34.f))[V]]
				+ SOverlay::Slot().VAlign(VAlign_Top)[SNew(SBox).HeightOverride(3.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Th.Danger)]]
			]
		]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 38.f))[CText(CT(TEXT("Up / Down  Navigate      Enter  Select      Esc  Campaign")), 12, Th.Dim, TEXT("Regular"), 60)];
	SetContent(Body, SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.09f, 0.004f, 0.004f, 0.80f)));
}

// ─── Codex ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildCodex()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	TArray<FBRCodexEntry> Raw;
	if (C) { C->Codex(Raw); }
	// group by category in a fixed order
	static const TCHAR* Order[] = {TEXT("World"), TEXT("People"), TEXT("Organisations"), TEXT("Evidence"), TEXT("Transcripts"), TEXT("News")};
	CodexList.Reset();
	for (const TCHAR* Cat : Order) { for (const FBRCodexEntry& E : Raw) { if (E.Category.ToString() == Cat) { CodexList.Add(E); } } }
	for (const FBRCodexEntry& E : Raw)
	{
		bool bKnown = false;
		for (const TCHAR* Cat : Order) { bKnown |= E.Category.ToString() == Cat; }
		if (!bKnown) { CodexList.Add(E); }
	}
	if (C && !C->CodexFocus.IsNone())
	{
		for (int32 I = 0; I < CodexList.Num(); ++I) { if (CodexList[I].Id == C->CodexFocus) { SelCodex = I; } }
		C->CodexFocus = NAME_None;
	}
	SelCodex = CodexList.Num() > 0 ? FMath::Clamp(SelCodex, 0, CodexList.Num() - 1) : 0;
	int32 Un = 0;
	for (const FBRCodexEntry& E : CodexList) { Un += E.bUnlocked ? 1 : 0; }

	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	SAssignNew(ListScroll, SScrollBox).ScrollBarVisibility(EVisibility::Collapsed) + SScrollBox::Slot()[List];
	FString LastCat;
	for (int32 I = 0; I < CodexList.Num(); ++I)
	{
		const FBRCodexEntry& E = CodexList[I];
		if (E.Category.ToString() != LastCat)
		{
			LastCat = E.Category.ToString();
			List->AddSlot().AutoHeight().Padding(16.f, I == 0 ? 0.f : 14.f, 0.f, 4.f)[Caption(E.Category)];
		}
		TSharedRef<SBRRow> R = NewRow(0, SBRRow::EKind::Button, E.bUnlocked ? E.Title : CT(TEXT("Classified file")), CT(E.bUnlocked ? TEXT("") : TEXT("Locked")),
			[this]() { if (Nav.Num() > Col0Count) { Column(1); } }, nullptr, false, false, true, FMath::Min(I, 99), ListScroll, true, 14);
		R->SetSelected(I == SelCodex);
		List->AddSlot().AutoHeight()[R];
	}
	if (CodexList.Num() == 0) { List->AddSlot().AutoHeight().Padding(16.f, 0.f)[Wrapped(CT(TEXT("No intel files yet.")), 14, Th.Dim)]; }
	TSharedRef<SVerticalBox> Left = SNew(SVerticalBox);
	Left->AddSlot().AutoHeight().Padding(16.f, 0.f, 16.f, 10.f)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f)[Caption(CT(TEXT("Intel files")), true)]
		+ SHorizontalBox::Slot().AutoWidth()[CText(CT(FString::Printf(TEXT("%d of %d"), Un, CodexList.Num())), 12, Th.Dim, TEXT("Bold"), 60)]
	];
	Left->AddSlot().FillHeight(1.f)[ListScroll.ToSharedRef()];
	Detail = SNew(SBox);
	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(430.f)[Panel(Left, 0.f, 16.f)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[Panel(Detail.ToSharedRef(), 36.f, 28.f)];
	Col0Count = CountCol(0);
	BuildCodexDetail();
	SetContent(Frame(CT(TEXT("Campaign  /  Intel files")), Body, CT(TEXT("Up / Down  Navigate      Esc  Back"))), CScrim(0.66f));
}

void SBRMenu::BuildCodexDetail()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	if (!Detail.IsValid()) { return; }
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	if (!CodexList.IsValidIndex(SelCodex))
	{
		V->AddSlot().AutoHeight()[Wrapped(CT(TEXT("Intel files unlock as the campaign goes on.")), 15, Th.Dim)];
		Detail->SetContent(V);
		return;
	}
	const FBRCodexEntry& E = CodexList[SelCodex];
	V->AddSlot().AutoHeight()[Caption(E.Category, true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 14.f)[CText(E.bUnlocked ? E.Title : CT(TEXT("Classified file")), 36, Th.Text, TEXT("Bold"), 20, true)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 16.f)[CLine(Th.Line)];
	if (E.bUnlocked)
	{
		TSharedRef<SScrollBox> Sc = SNew(SScrollBox);
		TArray<FString> Paras;
		E.Body.ToString().ParseIntoArray(Paras, TEXT("\n\n"), true);
		for (const FString& P : Paras) { Sc->AddSlot().Padding(0.f, 0.f, 0.f, 12.f)[CPara(CT(P.TrimStartAndEnd()), 16, FMath::Lerp(Th.Dim, Th.Text, 0.75f))]; }
		ScrollTargets.Reset();   // the detail is rebuilt on every selection: only the current file scrolls
		V->AddSlot().FillHeight(1.f)[Scrolled(Sc)];
	}
	else
	{
		static const float Ws[] = {0.92f, 0.78f, 0.86f, 0.55f, 0.9f, 0.7f};
		for (float W : Ws)
		{
			V->AddSlot().AutoHeight().Padding(0.f, 6.f, (1.f - W) * 700.f, 6.f)[SNew(SBox).HeightOverride(14.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(FLinearColor(1.f, 1.f, 1.f, 0.07f))]];
		}
		V->AddSlot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)[CText(CT(TEXT("Unlocked by what you find and do in the campaign.")), 14, Th.Dim)];
	}
	Detail->SetContent(V);
}

// ─── Ending ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildEnding()
{
	using namespace BRCampScr;
	if (UBRGameFlowSubsystem* Fh = Owner.Get(); Fh && Fh->GetHud()) { Fh->GetHud()->Toasts.Reset(); }   // no play-time toast over the report header
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	if (CampView == ECampView::Credits) { BuildCredits(); return; }
	FBREndingInfo E;
	if (!C || !C->Ending(E))
	{
		SetContent(Frame(CT(TEXT("Epilogue")), Wrapped(CT(TEXT("The campaign has not ended yet.")), 15, Th.Dim), CT(TEXT("Esc  Back"))), CScrim(0.7f));
		return;
	}
	StartScreenLines(TEXT("ending:") + E.Id.ToString(), E.Lines);

	// title card
	TSharedRef<SVerticalBox> Top = SNew(SVerticalBox);
	Top->AddSlot().AutoHeight()[Caption(CT(FString::Printf(TEXT("Epilogue   ·   %s"), *C->Title().ToString())), true)];
	Top->AddSlot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[CText(CT(E.Title.ToString().ToUpper()), 58, Th.Text, TEXT("Bold"), 240)];
	Top->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[SNew(SBox).WidthOverride(120.f).HeightOverride(3.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Th.Accent)]];

	// left: narrative, transcript, stats, actions
	// W13 UI overflow fix: narrative + campaign stats scroll together; the transcript and the buttons stay pinned
	TSharedRef<SVerticalBox> L = SNew(SVerticalBox);
	TSharedRef<SScrollBox> Sc = SNew(SScrollBox);
	{
		TArray<FString> Paras;
		E.Text.ToString().ParseIntoArray(Paras, TEXT("\n\n"), true);
		for (const FString& P : Paras) { Sc->AddSlot().Padding(0.f, 0.f, 0.f, 12.f)[CPara(CT(P.TrimStartAndEnd()), 16, FMath::Lerp(Th.Dim, Th.Text, 0.78f))]; }
	}
	if (E.Stats.Num() > 0)
	{
		TSharedRef<SVerticalBox> Sv = SNew(SVerticalBox);
		Sv->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 6.f)[Caption(CT(TEXT("Your campaign")))];
		TSharedRef<SHorizontalBox> Cols = SNew(SHorizontalBox);
		TSharedRef<SVerticalBox> C0 = SNew(SVerticalBox), C1 = SNew(SVerticalBox);
		for (int32 I = 0; I < E.Stats.Num(); ++I)
		{
			const FBRHudLine& Ln = E.Stats[I];
			(I % 2 == 0 ? C0 : C1)->AddSlot().AutoHeight().Padding(0.f, 2.f)[KV(Ln.Label, Ln.Value, Ln.Color == FLinearColor::White ? Th.Text : Ln.Color)];
		}
		Cols->AddSlot().FillWidth(1.f).Padding(0.f, 0.f, 18.f, 0.f)[C0];
		Cols->AddSlot().FillWidth(1.f)[C1];
		Sv->AddSlot().AutoHeight()[Cols];
		Sc->AddSlot().Padding(0.f, 4.f, 0.f, 4.f)[Sv];
	}
	{
		TSharedRef<SVerticalBox> Nv = SNew(SVerticalBox);
		Nv->AddSlot().FillHeight(1.f)[Scrolled(Sc)];
		Nv->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Transcript(false)];
		L->AddSlot().FillHeight(1.f)[Panel(Nv, 28.f, 20.f)];
	}
	{
		WantFocus = Nav.Num();
		TSharedRef<SHorizontalBox> Bt = SNew(SHorizontalBox);
		Bt->AddSlot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)[Button(0, CT(TEXT("Credits")), [this]() { CampView = ECampView::Credits; ShowScreen(EBRScreen::Ending, true); }, true)];
		Bt->AddSlot().FillWidth(1.f)[Button(0, CT(TEXT("Back to the campaign")), [this]() { StopScreenLines(); OpenCampaignRoot(); })];
		L->AddSlot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)[Bt];
	}

	// right: evidence board + fates
	TSharedRef<SVerticalBox> R = SNew(SVerticalBox);
	auto Grid = [](const TArray<TSharedRef<SWidget>>& Cards) -> TSharedRef<SWidget>
	{
		TSharedRef<SVerticalBox> G = SNew(SVerticalBox);
		for (int32 I = 0; I < Cards.Num(); I += 2)
		{
			TSharedRef<SHorizontalBox> Row = SNew(SHorizontalBox);
			Row->AddSlot().FillWidth(1.f).Padding(0.f, 0.f, 8.f, 0.f)[Cards[I]];
			TSharedRef<SWidget> Second = SNew(SSpacer);
			if (I + 1 < Cards.Num()) { Second = Cards[I + 1]; }
			Row->AddSlot().FillWidth(1.f)[Second];
			G->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Row];
		}
		return G;
	};
	{
		TArray<TSharedRef<SWidget>> Cards;
		int32 Got = 0;
		for (const FBRHudLine& Ev : E.Evidence)
		{
			const FString Vs = Ev.Value.ToString();
			const bool bOk = Vs.StartsWith(TEXT("Collected")) || Vs.StartsWith(TEXT("Secured"));
			const bool bLost = Vs.StartsWith(TEXT("Lost"));
			Got += bOk ? 1 : 0;
			FString Why = Vs;
			if (bLost) { Why.RemoveFromStart(TEXT("Lost")); Why.RemoveFromStart(TEXT(":")); Why.TrimStartInline(); }
			else if (bOk) { Why.Reset(); }
			else if (Why.IsEmpty() || Why.StartsWith(TEXT("Not"))) { Why = TEXT("Never found."); }
			const FLinearColor Cc = bOk ? Th.Good : (bLost ? Th.Danger : Th.Dim);
			Cards.Add(SNew(SOverlay)
				+ SOverlay::Slot()[SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, bOk ? 0.065f : 0.035f)).Padding(FMargin(14.f, 9.f, 12.f, 9.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Left)[BRCampUI::Tag(bOk ? TEXT("Secured") : (bLost ? TEXT("Lost") : TEXT("Not found")), Cc, bOk)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 5.f, 0.f, 0.f)[CText(Ev.Label, 13, bOk ? Th.Text : BRUI::WithA(Th.Text, 0.7f), TEXT("Bold"), 0, true)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 2.f, 0.f, 0.f)[SNew(SBox).Visibility(Why.IsEmpty() ? EVisibility::Collapsed : EVisibility::Visible)[CPara(CT(Why), 11, Th.Dim)]]
				]]
				+ SOverlay::Slot().HAlign(HAlign_Left)[SNew(SBox).WidthOverride(3.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Cc)]]);
		}
		TSharedRef<SVerticalBox> Ev = SNew(SVerticalBox);
		Ev->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)[Caption(CT(TEXT("Evidence board")), true)]
			+ SHorizontalBox::Slot().AutoWidth()[CText(CT(FString::Printf(TEXT("%d of %d secured"), Got, E.Evidence.Num())), 12, Th.Dim, TEXT("Bold"), 60)]
		];
		Ev->AddSlot().AutoHeight()[Grid(Cards)];
		R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)[Panel(Ev, 22.f, 16.f)];
	}
	if (E.Fates.Num() > 0)
	{
		TArray<TSharedRef<SWidget>> Cards;
		for (const FBRHudLine& Fa : E.Fates)
		{
			FLinearColor Nc = Th.Accent;
			if (C)
			{
				static const TCHAR* Ids[] = {TEXT("reyes"), TEXT("mendel"), TEXT("varga"), TEXT("okafor"), TEXT("hollis"), TEXT("morrow"), TEXT("anchor"), TEXT("cardinal")};
				for (const TCHAR* Cid : Ids)
				{
					const UBRCampaignUi::FChar* Ch = C->Character(FName(Cid));
					if (Ch && Fa.Label.ToString().Contains(Ch->Name)) { Nc = Ch->Color; }
				}
			}
			Cards.Add(SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.045f)).Padding(FMargin(14.f, 9.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()[CText(CT(Fa.Label.ToString().ToUpper()), 11, Nc, TEXT("Bold"), 160)]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 3.f, 0.f, 0.f)[CPara(Fa.Value, 12, FMath::Lerp(Th.Dim, Th.Text, 0.5f))]
				]);
		}
		TSharedRef<SVerticalBox> Fv = SNew(SVerticalBox);
		Fv->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Caption(CT(TEXT("Where they are now")), true)];
		Fv->AddSlot().AutoHeight()[Grid(Cards)];
		R->AddSlot().AutoHeight()[Panel(Fv, 22.f, 16.f)];
	}
	TSharedRef<SScrollBox> RS = SNew(SScrollBox);
	RS->AddSlot()[R];

	TSharedRef<SWidget> Body = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 18.f)[Top]
		+ SVerticalBox::Slot().FillHeight(1.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)[L]
			+ SHorizontalBox::Slot().FillWidth(1.08f).Padding(18.f, 0.f, 0.f, 0.f)[Scrolled(RS)]
		];
	SetContent(Frame(CT(TEXT("Campaign  /  Epilogue")), Body, CT(TEXT("Left / Right  Navigate      PgUp / PgDn or wheel  Scroll      Enter  Select / skip line      Esc  Campaign"))), CScrim(0.78f));
}

void SBRMenu::BuildCredits()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRCampaignUi* C = Camp();
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight().HAlign(HAlign_Center)[Caption(CT(TEXT("A Ballistic Range campaign")), true)];
	V->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 6.f, 0.f, 4.f)[CText(CT(C ? C->Title().ToString().ToUpper() : FString(TEXT("MANDATE"))), 54, Th.Text, TEXT("Bold"), 300)];
	V->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 0.f, 0.f, 26.f)[CText(C ? C->Tagline() : FText::GetEmpty(), 15, Th.Dim, TEXT("Italic"))];
	auto Sec = [&](const TCHAR* Head, const TCHAR* Body)
	{
		V->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 10.f, 0.f, 3.f)[Caption(CT(Head))];
		V->AddSlot().AutoHeight().HAlign(HAlign_Center)[SNew(STextBlock).Text(CT(Body)).Font(BRUI::Font(TEXT("Regular"), 15)).ColorAndOpacity(Th.Text).Justification(ETextJustify::Center)];
	};
	Sec(TEXT("Story, missions and code"), TEXT("Built with Claude Code subagents for this range"));
	Sec(TEXT("Voices"), TEXT("Designed and generated with Qwen3-TTS VoiceDesign"));
	Sec(TEXT("Engine"), TEXT("Unreal Engine 5.8"));
	Sec(TEXT("A note"), TEXT("The Commonwealth of Arland, its parties, agencies and people are fictional.\nAny resemblance to real persons or events is coincidental."));
	V->AddSlot().AutoHeight().HAlign(HAlign_Center).Padding(0.f, 30.f, 0.f, 0.f)[SNew(SBox).WidthOverride(360.f)[Button(0, CT(TEXT("Back")), [this]() { CampView = ECampView::Normal; ShowScreen(EBRScreen::Ending, true); }, true)]];
	TSharedRef<SWidget> Body = SNew(SOverlay) + SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)[V];
	SetContent(Body, CScrim(0.86f));
}

// ─── Pause (campaign) ───────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildCampaignPause()
{
	using namespace BRCampScr;
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	UBRCampaignUi* C = Camp();
	auto Go = [F](EBRScreen S) { return [F, S]() { if (F) { F->Push(S); } }; };
	const FName Mission = C ? C->ActiveMission() : NAME_None;
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(CT(TEXT("Paused  ·  campaign")), true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 4.f)[CText(C ? C->MissionTitle(Mission) : CT(TEXT("Mission")), 32, Th.Text, TEXT("Bold"), 20)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 20.f)[CText(C ? UBRCampaignUi::DifficultyName(C->Difficulty()) : FText::GetEmpty(), 14, Th.Dim)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Button(0, CT(TEXT("Resume")), [F]() { if (F) { F->CloseMenu(); } }, true)];
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Restart mission")), [this]()
	{
		UBRCampaignUi* Cu = Camp();
		UBRGameFlowSubsystem* Fl = Owner.Get();
		if (Cu) { Cu->RetryMission(); }
		if (Fl) { Fl->CloseMenu(); }
	})];
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Abort mission")), [this]()
	{
		Confirm(CT(TEXT("Abort the mission?")), CT(TEXT("This run is lost. Missions you have already completed and your choices in them are kept.")), CT(TEXT("Abort mission")), [this]()
		{
			if (UBRCampaignUi* Cu = Camp()) { Cu->AbortMission(); }
			OpenCampaignRoot();
		}, true);
	}, false, true)];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Button(0, CT(TEXT("Settings")), Go(EBRScreen::Settings))];
	V->AddSlot().AutoHeight()[Button(0, CT(TEXT("Controls")), Go(EBRScreen::Controls))];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Button(0, CT(TEXT("Quit game")), [F]() { if (F) { F->QuitGame(); } }, false, true)];
	// right: where the mission stands (objectives) and the use-of-force rulings so far
	TSharedRef<SVerticalBox> Info = SNew(SVerticalBox);
	{
		TArray<FBRObjective> Os;
		if (C) { C->Objectives(Os); }
		Info->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Caption(CT(TEXT("Objectives")), true)];
		if (Os.Num() == 0) { Info->AddSlot().AutoHeight()[CText(CT(TEXT("No objectives yet.")), 14, Th.Dim)]; }
		for (const FBRObjective& O : Os)
		{
			const bool bDone = O.State == FBRObjective::EState::Done, bFail = O.State == FBRObjective::EState::Failed;
			const FLinearColor Mc = bDone ? Th.Good : (bFail ? Th.Danger : (O.bOptional ? Th.Dim : Th.Accent));
			FString Tx = O.Text.ToString() + (O.bOptional ? TEXT("  (optional)") : TEXT(""));
			if (O.Count > 0) { Tx += FString::Printf(TEXT("   %d / %d"), FMath::Min(O.Progress, O.Count), O.Count); }
			Info->AddSlot().AutoHeight().Padding(0.f, 2.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Top).Padding(0.f, 6.f, 12.f, 0.f)[SNew(SBox).WidthOverride(8.f).HeightOverride(8.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Mc)]]
				+ SHorizontalBox::Slot().FillWidth(1.f)[CPara(CT(Tx), 14, bDone ? Th.Dim : (bFail ? Th.Danger : Th.Text))]
			];
		}
		const TArray<FBRJudgmentEvent> Rs = C ? C->MissionRulings() : TArray<FBRJudgmentEvent>();
		Info->AddSlot().AutoHeight().Padding(0.f, 18.f, 0.f, 6.f)[Caption(CT(FString::Printf(TEXT("Use of force so far  \u00B7  %d"), Rs.Num())))];
		Info->AddSlot().AutoHeight()[SNew(SBox).MaxDesiredHeight(220.f)[Scrolled(RulingsList(Rs, CT(TEXT("No shots have hit a person."))))]];
	}
	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(FMargin(110.f, 0.f, 0.f, 0.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(500.f)[Panel(V, 30.f, 26.f)]]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(18.f, 0.f, 0.f, 0.f)[SNew(SBox).WidthOverride(620.f)[Panel(Info, 30.f, 24.f, false)]]
		]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 38.f))[CText(CT(TEXT("Up / Down  Navigate      Enter  Select      Esc  Resume")), 12, Th.Dim, TEXT("Regular"), 60)];
	SetContent(Body, CScrim(0.5f));
}
