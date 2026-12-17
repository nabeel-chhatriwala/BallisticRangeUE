#include "UI/SBRMenu.h"

#include "Ask/BRAskSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/GameUserSettings.h"
#include "Game/BRLoadoutSubsystem.h"
#include "Game/BRModeSubsystem.h"
#include "Campaign/BRCampaignSubsystem.h"
#include "UI/BRCampaignUi.h"
#include "GenericPlatform/GenericApplication.h"
#include "InputCoreTypes.h"
#include "Styling/StyleDefaults.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

// ─── demo data (-BRMenuTest only, used while the MODES / ARMORY lists are still empty) ───────────────────────────────────
namespace
{
using namespace BRUI;

FText T(const FString& S) { return FText::FromString(S); }
FText T(const TCHAR* S) { return FText::FromString(S); }

FBRModeOption MakeOpt(const TCHAR* Key, const TCHAR* Label, TArray<FString> Vals, int32 Def = 0, const TCHAR* Help = TEXT(""))
{
	FBRModeOption O;
	O.Key = FName(Key);
	O.Label = T(Label);
	O.Values = Vals;
	O.Default = Def;
	O.Help = T(Help);
	return O;
}

FBRModeInfo MakeMode(const TCHAR* Id, const TCHAR* Name, const TCHAR* Cat, const TCHAR* Desc, const TCHAR* Brief, TArray<FBRModeOption> Opts, TArray<FName> Guns)
{
	FBRModeInfo M;
	M.Id = FName(Id);
	M.Name = T(Name);
	M.Category = T(Cat);
	M.Description = T(Desc);
	M.Briefing = T(Brief);
	M.Options = Opts;
	M.SuggestedGuns = Guns;
	return M;
}

const TArray<FBRModeInfo>& DemoModes()
{
	static TArray<FBRModeInfo> M;
	if (M.Num() == 0)
	{
		M.Add(MakeMode(TEXT("drills"), TEXT("Pistol Drills"), TEXT("Training"), TEXT("Timed pistol drills on paper and steel with a par time and hit factor scoring."),
		               TEXT("Start with the pistol at low ready. On the beep, engage the targets as fast as accuracy allows.\nScore = points / time (hit factor). Alpha 5, Charlie 3, Delta 1, miss -10.\nPress R to reload; the timer stops after the last required hit."),
		               {MakeOpt(TEXT("drill"), TEXT("Drill"), {TEXT("bill"), TEXT("elpres"), TEXT("failure")}, 0, TEXT("Bill Drill: six shots at one target.")),
		                MakeOpt(TEXT("distance"), TEXT("Distance"), {TEXT("5 m"), TEXT("7 m"), TEXT("10 m"), TEXT("15 m")}, 1)},
		               {FName("p17")}));
		M.Add(MakeMode(TEXT("longrange"), TEXT("Long Range"), TEXT("Training"), TEXT("Dial the turret, read the wind and place a round on a distant plate."),
		               TEXT("Targets stand between 300 m and 1000 m. Use the scope turrets (arrow keys) and the dope panel.\nEach target scores by group radius; wind changes between strings."),
		               {MakeOpt(TEXT("dist"), TEXT("Distance"), {TEXT("300 m"), TEXT("500 m"), TEXT("800 m"), TEXT("1000 m")}, 1),
		                MakeOpt(TEXT("wind"), TEXT("Wind"), {TEXT("Off"), TEXT("Light"), TEXT("Gusting")}, 1)},
		               {FName("m700"), FName("m82")}));
		M.Add(MakeMode(TEXT("humans"), TEXT("Threat Response"), TEXT("Challenge"), TEXT("Scored run against human targets that move and react."),
		               TEXT("Neutralise every threat. Hitting a bystander costs points. Time bonus for a clean run."),
		               {MakeOpt(TEXT("count"), TEXT("Threats"), {TEXT("3"), TEXT("5"), TEXT("8")}, 1)}, {FName("ar15")}));
		M.Add(MakeMode(TEXT("free"), TEXT("Free Range"), TEXT("Sandbox"), TEXT("The open range: every gun, every target, every key. Nothing is scored."),
		               TEXT("Shoot what you like. H resets the range."), {}, {}));
		M.Add(MakeMode(TEXT("lab"), TEXT("Ballistics Lab"), TEXT("Lab"), TEXT("Gel blocks, penetration and wound-cavity experiments."),
		               TEXT("Fire into the calibrated gel blocks and read the shot card."), {}, {FName("m82")}));
	}
	return M;
}

FBRGunInfo MakeGun(const TCHAR* Id, const TCHAR* Name, const TCHAR* Cal, const TCHAR* Desc, TArray<TPair<FString, FString>> Stats)
{
	FBRGunInfo G;
	G.Id = FName(Id);
	G.Name = T(Name);
	G.Calibre = T(Cal);
	G.Description = T(Desc);
	for (const TPair<FString, FString>& S : Stats)
	{
		FBRHudLine L;
		L.Label = T(S.Key);
		L.Value = T(S.Value);
		G.Stats.Add(L);
	}
	G.Optics = {FName("iron"), FName("reddot"), FName("scope_5_25")};
	G.OpticNames = {T(TEXT("Iron sights")), T(TEXT("Red dot")), T(TEXT("5-25x scope"))};
	G.Ammo = {FName("fmj"), FName("hp")};
	G.AmmoNames = {T(TEXT("Full metal jacket")), T(TEXT("Hollow point"))};
	G.ZeroRangesM = {25, 50, 100, 200};
	return G;
}

const TArray<FBRGunInfo>& DemoGuns()
{
	static TArray<FBRGunInfo> G;
	if (G.Num() == 0)
	{
		G.Add(MakeGun(TEXT("p17"), TEXT("P17 pistol"), TEXT("9x19 mm Parabellum"), TEXT("Compact striker-fired service pistol."),
		              {{TEXT("Barrel"), TEXT("114 mm")}, {TEXT("Muzzle velocity"), TEXT("360 m/s")}, {TEXT("Magazine"), TEXT("17")}, {TEXT("Weight"), TEXT("0.9 kg")}}));
		G.Add(MakeGun(TEXT("ar15"), TEXT("AR-15 carbine"), TEXT("5.56x45 mm NATO"), TEXT("Gas-operated semi-automatic rifle."),
		              {{TEXT("Barrel"), TEXT("406 mm")}, {TEXT("Muzzle velocity"), TEXT("890 m/s")}, {TEXT("Magazine"), TEXT("30")}, {TEXT("Weight"), TEXT("3.0 kg")}}));
		G.Add(MakeGun(TEXT("m700"), TEXT("M700 rifle"), TEXT(".308 Winchester"), TEXT("Bolt-action precision rifle."),
		              {{TEXT("Barrel"), TEXT("610 mm")}, {TEXT("Muzzle velocity"), TEXT("810 m/s")}, {TEXT("Magazine"), TEXT("5")}, {TEXT("Weight"), TEXT("4.5 kg")}}));
		G.Add(MakeGun(TEXT("m82"), TEXT("M82 anti-materiel"), TEXT(".50 BMG"), TEXT("Semi-automatic heavy rifle."),
		              {{TEXT("Barrel"), TEXT("737 mm")}, {TEXT("Muzzle velocity"), TEXT("853 m/s")}, {TEXT("Magazine"), TEXT("10")}, {TEXT("Weight"), TEXT("14.0 kg")}}));
	}
	return G;
}

const TArray<FBRModeOption>& DemoHuman()
{
	static TArray<FBRModeOption> H;
	if (H.Num() == 0)
	{
		H.Add(MakeOpt(TEXT("count"), TEXT("Humans on the range"), {TEXT("0"), TEXT("2"), TEXT("4"), TEXT("6")}, 3, TEXT("How many generated targets stand on the range.")));
		H.Add(MakeOpt(TEXT("behaviour"), TEXT("Behaviour"), {TEXT("Standing"), TEXT("Walking"), TEXT("Patrolling")}, 0, TEXT("Idle pose, slow walkers or a patrol route.")));
		H.Add(MakeOpt(TEXT("armor"), TEXT("Body armour"), {TEXT("None"), TEXT("Soft vest")}, 0, TEXT("Soft armour stops handgun rounds, not rifle rounds.")));
	}
	return H;
}

void Cycle(int32& Idx, int32 Num, int32 Dir)
{
	if (Num > 0) { Idx = ((Idx + Dir) % Num + Num) % Num; }
}

TSharedRef<SWidget> TextW(const FText& Tx, int32 Px, const FLinearColor& C, const TCHAR* Face = TEXT("Regular"), int32 Sp = 0, bool bWrap = false)
{
	return SNew(STextBlock).Text(Tx).Font(BRUI::Font(Face, Px, Sp)).ColorAndOpacity(C).AutoWrapText(bWrap);
}

TSharedRef<SWidget> HLine(const FLinearColor& C, float H = 1.f)
{
	return SNew(SBox).HeightOverride(H)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(C)];
}

TSharedRef<SWidget> Chip(const FString& S)
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(SBorder)
		.BorderImage(BRUI::White())
		.BorderBackgroundColor(FLinearColor(1.f, 1.f, 1.f, 0.10f))
		.Padding(FMargin(9.f, 3.f))
		[
			SNew(STextBlock).Text(T(S)).Font(BRUI::Font(TEXT("Bold"), 12, 40)).ColorAndOpacity(Th.Text)
		];
}

/** "Shift + W" / "+ / -" -> chips with dim glue. Tokens "+" and "/" are glue unless the spec starts with them (then literal). */
TSharedRef<SWidget> Chips(const FString& Spec)
{
	TArray<FString> Parts;
	Spec.ParseIntoArray(Parts, TEXT(" "), true);
	TSharedRef<SHorizontalBox> Box = SNew(SHorizontalBox);
	for (int32 I = 0; I < Parts.Num(); ++I)
	{
		const bool bGlue = (Parts[I] == TEXT("+") || Parts[I] == TEXT("/") || Parts[I] == TEXT("or")) && I > 0 && I < Parts.Num() - 1;
		Box->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(bGlue ? FMargin(7.f, 0.f) : FMargin(0.f, 0.f, 4.f, 0.f))
		[
			bGlue ? TextW(T(Parts[I] == TEXT("or") ? TEXT("or") : Parts[I]), 12, BRUI::Get().Dim) : Chip(Parts[I])
		];
	}
	return Box;
}
}

// ─── construction / framework ───────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::Construct(const FArguments&, UBRGameFlowSubsystem* InOwner)
{
	Owner = InOwner;
	SetVisibility(EVisibility::Visible);
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SAssignNew(BackdropHolder, SBorder).BorderImage(FStyleDefaults::GetNoBrush()).Padding(0.f)
		]
		+ SOverlay::Slot()
		[
			SAssignNew(Content, SBorder).BorderImage(FStyleDefaults::GetNoBrush()).Padding(0.f)
		]
	];
}

const TArray<FBRModeInfo>& SBRMenu::Modes() const
{
	static const TArray<FBRModeInfo> Empty;
	if (UBRGameFlowSubsystem* F = Owner.Get())
	{
		if (UBRModeSubsystem* M = UBRModeSubsystem::Get(F))
		{
			if (M->GetModes().Num() > 0) { return M->GetModes(); }
		}
		if (F->IsDemo()) { return DemoModes(); }
	}
	return Empty;
}

const TArray<FBRGunInfo>& SBRMenu::Guns() const
{
	static const TArray<FBRGunInfo> Empty;
	if (UBRGameFlowSubsystem* F = Owner.Get())
	{
		if (UBRLoadoutSubsystem* L = UBRLoadoutSubsystem::Get(F))
		{
			if (L->GetGuns().Num() > 0) { return L->GetGuns(); }
		}
		if (F->IsDemo()) { return DemoGuns(); }
	}
	return Empty;
}

const TArray<FBRModeOption>& SBRMenu::HumanOpts() const
{
	static const TArray<FBRModeOption> Empty;
	if (UBRGameFlowSubsystem* F = Owner.Get())
	{
		if (UBRModeSubsystem* M = UBRModeSubsystem::Get(F))
		{
			if (M->GetHumanOptions().Num() > 0) { return M->GetHumanOptions(); }
		}
		if (F->IsDemo()) { return DemoHuman(); }
	}
	return Empty;
}

const FBRGunInfo* SBRMenu::GunById(FName Id) const
{
	for (const FBRGunInfo& G : Guns())
	{
		if (G.Id == Id) { return &G; }
	}
	return nullptr;
}

FText SBRMenu::ModeName(FName Id) const
{
	for (const FBRModeInfo& M : Modes())
	{
		if (M.Id == Id) { return M.Name; }
	}
	return Id.IsNone() ? FText::GetEmpty() : T(Id.ToString());
}

FString SBRMenu::OptLabel(const FBRModeOption& O, int32 Idx) const
{
	if (O.Labels.IsValidIndex(Idx)) { return O.Labels[Idx].ToString(); }
	return O.Values.IsValidIndex(Idx) ? O.Values[Idx] : FString();
}

TSharedRef<SBRRow> SBRMenu::NewRow(int32 Col, SBRRow::EKind Kind, TAttribute<FText> Label, TAttribute<FText> Value, TFunction<void()> OnClick, TFunction<void(int32)> OnAdjust,
                                   bool bPrimary, bool bDanger, TAttribute<bool> Enabled, int32 NavTag, TSharedPtr<SScrollBox> Scroll, bool bCompact, int32 FontPx)
{
	TSharedPtr<TWeakPtr<SBRRow>> Holder = MakeShared<TWeakPtr<SBRRow>>();
	TSharedRef<SBRRow> R = SNew(SBRRow)
		.Kind(Kind).Label(Label).Value(Value).Primary(bPrimary).Danger(bDanger).Enabled(Enabled).Compact(bCompact).FontPx(FontPx)
		.OnClick(FSimpleDelegate::CreateLambda([OnClick]() { if (OnClick) { OnClick(); } }))
		.OnAdjust(SBRRow::FOnAdjust::CreateLambda([OnAdjust](int32 D) { if (OnAdjust) { OnAdjust(D); } }))
		.OnFocused(FSimpleDelegate::CreateLambda([this, Holder]()
		{
			const TSharedPtr<SBRRow> P = Holder->Pin();
			for (int32 I = 0; P.IsValid() && I < Nav.Num(); ++I)
			{
				if (Nav[I].Row == P) { SetFocus(I, true); break; }
			}
		}));
	*Holder = R;
	FNavItem Item;
	Item.Row = R;
	Item.Col = Col;
	Item.Tag = NavTag;
	Item.Scroll = Scroll;
	Nav.Add(Item);
	return R;
}

TSharedRef<SBRRow> SBRMenu::Button(int32 Col, const FText& Label, TFunction<void()> OnClick, bool bPrimary, bool bDanger, TAttribute<bool> Enabled, int32 NavTag,
                                   TSharedPtr<SScrollBox> Scroll, bool bCompact)
{
	return NewRow(Col, SBRRow::EKind::Button, Label, TAttribute<FText>(), OnClick, nullptr, bPrimary, bDanger, Enabled, NavTag, Scroll, bCompact);
}

TSharedRef<SBRRow> SBRMenu::Selector(int32 Col, TAttribute<FText> Label, TAttribute<FText> Value, TFunction<void(int32)> OnAdjust, TAttribute<bool> Enabled, int32 NavTag,
                                     TSharedPtr<SScrollBox> Scroll)
{
	return NewRow(Col, SBRRow::EKind::Selector, Label, Value, nullptr, OnAdjust, false, false, Enabled, NavTag, Scroll);
}

TSharedRef<SWidget> SBRMenu::Panel(TSharedRef<SWidget> Child, float PadX, float PadY, bool bAccent) const
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(SOverlay)
		+ SOverlay::Slot()
		[
			SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(Th.Panel).Padding(FMargin(PadX, PadY))[Child]
		]
		+ SOverlay::Slot().VAlign(VAlign_Top)
		[
			SNew(SBox).HeightOverride(bAccent ? 2.f : 1.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(bAccent ? Th.Accent : Th.Line)]
		];
}

TSharedRef<SWidget> SBRMenu::Caption(const FText& Tx, bool bAccent) const
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(STextBlock).Text(FText::FromString(Tx.ToString().ToUpper())).Font(BRUI::Font(TEXT("Bold"), 11, 220)).ColorAndOpacity(bAccent ? Th.Accent : Th.Dim);
}

TSharedRef<SWidget> SBRMenu::Wrapped(TAttribute<FText> Tx, int32 Px, const FLinearColor& C, float) const
{
	return SNew(STextBlock).Text(Tx).Font(BRUI::Font(TEXT("Regular"), Px)).ColorAndOpacity(C).AutoWrapText(true).LineHeightPercentage(1.18f);
}

TSharedRef<SWidget> SBRMenu::KV(const FText& K, const FText& V, const FLinearColor& VC) const
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[TextW(K, 14, Th.Dim)]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[TextW(V, 14, VC, TEXT("Bold"))];
}

TSharedRef<SWidget> SBRMenu::Frame(const FText& Crumb, TSharedRef<SWidget> Body, const FText& Hints) const
{
	const BRUI::FTheme& Th = BRUI::Get();
	return SNew(SOverlay)
		+ SOverlay::Slot().Padding(FMargin(80.f, 46.f, 80.f, 0.f)).VAlign(VAlign_Top)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[TextW(T(Th.Title), 13, Th.Accent, TEXT("Bold"), 240)]
				+ SHorizontalBox::Slot().AutoWidth().Padding(14.f, 0.f).VAlign(VAlign_Center)[TextW(T(TEXT("/")), 13, Th.Dim)]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[TextW(FText::FromString(Crumb.ToString().ToUpper()), 13, Th.Text, TEXT("Bold"), 240)]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)[HLine(Th.Line)]
		]
		+ SOverlay::Slot().Padding(FMargin(80.f, 106.f, 80.f, 84.f))[Body]
		+ SOverlay::Slot().Padding(FMargin(80.f, 0.f, 80.f, 32.f)).VAlign(VAlign_Bottom)[TextW(Hints, 12, Th.Dim, TEXT("Regular"), 60)];
}

void SBRMenu::ClearNav()
{
	Nav.Reset();
	Focus = -1;
	Col0Count = 0;
	Detail.Reset();
	ListScroll.Reset();
	HelpText.Reset();
	ScrollTargets.Reset();   // W13 UI
}

int32 SBRMenu::ColCount() const
{
	int32 M = 0;
	for (const FNavItem& N : Nav) { M = FMath::Max(M, N.Col + 1); }
	return M;
}

int32 SBRMenu::CountCol(int32 Col) const
{
	int32 C = 0;
	for (const FNavItem& N : Nav) { C += N.Col == Col ? 1 : 0; }
	return C;
}

void SBRMenu::SetContent(TSharedRef<SWidget> Body, TSharedRef<SWidget> Backdrop)
{
	Content->SetContent(Body);
	BackdropHolder->SetContent(Backdrop);
}

void SBRMenu::SetFocus(int32 Idx, bool)
{
	if (!Nav.IsValidIndex(Idx) || Idx == Focus) { return; }
	if (Nav.IsValidIndex(Focus)) { Nav[Focus].Row->SetFocused(false); }
	Focus = Idx;
	const FNavItem& It = Nav[Idx];
	It.Row->SetFocused(true);
	if (TSharedPtr<SScrollBox> S = It.Scroll.Pin()) { S->ScrollDescendantIntoView(It.Row, true, EDescendantScrollDestination::IntoView, 40.f); }
	if (bBuilding) { return; }
	if (Screen == EBRScreen::Modes && It.Col == 0 && It.Tag >= 0 && It.Tag != SelMode)
	{
		SelMode = It.Tag;
		for (const FNavItem& N : Nav) { if (N.Col == 0) { N.Row->SetSelected(N.Tag == SelMode); } }
		RefreshDetail(false);
	}
	else if (Screen == EBRScreen::Loadout && It.Col == 0 && It.Tag >= 0 && It.Tag != Slot)
	{
		Slot = It.Tag;
		for (const FNavItem& N : Nav) { if (N.Col == 0) { N.Row->SetSelected(N.Tag == Slot); } }
		RefreshDetail(false);
	}
	else if ((Screen == EBRScreen::Campaign || Screen == EBRScreen::Codex) && It.Col == 0 && It.Tag >= 0 && It.Tag < 100)   // W13 UI
	{
		int32& Sel = Screen == EBRScreen::Campaign ? SelChapter : SelCodex;
		if (It.Tag != Sel)
		{
			Sel = It.Tag;
			for (const FNavItem& N : Nav) { if (N.Col == 0 && N.Tag >= 0 && N.Tag < 100) { N.Row->SetSelected(N.Tag == Sel); } }
			RefreshDetail(false);
		}
	}
	else if (Screen == EBRScreen::Humans && It.Tag >= 0)
	{
		const TArray<FBRModeOption>& H = HumanOpts();
		HelpStr = H.IsValidIndex(It.Tag) ? H[It.Tag].Help.ToString() : FString();
	}
}

void SBRMenu::Step(int32 Dir)
{
	if (Nav.Num() == 0) { return; }
	if (!Nav.IsValidIndex(Focus)) { SetFocus(0); return; }
	const int32 Col = Nav[Focus].Col;
	int32 I = Focus;
	for (int32 N = 0; N < Nav.Num(); ++N)
	{
		I = (I + Dir + Nav.Num()) % Nav.Num();
		if (Nav[I].Col == Col && Nav[I].Row->IsRowEnabled()) { SetFocus(I); return; }
	}
}

void SBRMenu::Column(int32 Dir)
{
	const int32 Cols = ColCount();
	if (Cols < 2 || !Nav.IsValidIndex(Focus)) { return; }
	const int32 Target = FMath::Clamp(Nav[Focus].Col + Dir, 0, Cols - 1);
	if (Target == Nav[Focus].Col) { return; }
	int32 Pick = INDEX_NONE;
	for (int32 I = 0; I < Nav.Num(); ++I)
	{
		if (Nav[I].Col != Target || !Nav[I].Row->IsRowEnabled()) { continue; }
		if (Pick == INDEX_NONE) { Pick = I; }
		if (Target == 0 && ((Screen == EBRScreen::Modes && Nav[I].Tag == SelMode) || (Screen == EBRScreen::Loadout && Nav[I].Tag == Slot) ||
		                    (Screen == EBRScreen::Campaign && Nav[I].Tag == SelChapter) || (Screen == EBRScreen::Codex && Nav[I].Tag == SelCodex))) { Pick = I; break; }
	}
	if (Pick != INDEX_NONE)
	{
		// moving within the list must not retarget the detail panel: SetFocus only retargets on a different tag
		SetFocus(Pick);
	}
}

bool SBRMenu::HandleKey(const FKey& K)
{
	if (HandleCampaignKey(K)) { return true; }   // W13 UI: confirm dialog, voiced-line skip, campaign Esc routes
	if (K == EKeys::Escape || K == EKeys::Gamepad_Special_Right || K == EKeys::Gamepad_FaceButton_Right)
	{
		if (UBRGameFlowSubsystem* F = Owner.Get()) { F->Back(); }
		return true;
	}
	if (K == EKeys::Up || K == EKeys::W || K == EKeys::Gamepad_DPad_Up || K == EKeys::Gamepad_LeftStick_Up) { Step(-1); return true; }
	if (K == EKeys::Down || K == EKeys::S || K == EKeys::Gamepad_DPad_Down || K == EKeys::Gamepad_LeftStick_Down) { Step(1); return true; }
	if (K == EKeys::Left || K == EKeys::A || K == EKeys::Gamepad_DPad_Left || K == EKeys::Gamepad_LeftStick_Left)
	{
		if (Nav.IsValidIndex(Focus) && Nav[Focus].Row->IsSelector()) { Nav[Focus].Row->Adjust(-1); } else { Column(-1); }
		return true;
	}
	if (K == EKeys::Right || K == EKeys::D || K == EKeys::Gamepad_DPad_Right || K == EKeys::Gamepad_LeftStick_Right)
	{
		if (Nav.IsValidIndex(Focus) && Nav[Focus].Row->IsSelector()) { Nav[Focus].Row->Adjust(1); } else { Column(1); }
		return true;
	}
	if (K == EKeys::Tab) { Column(Nav.IsValidIndex(Focus) && Nav[Focus].Col + 1 < ColCount() ? 1 : -1); return true; }
	if (K == EKeys::Enter || K == EKeys::SpaceBar || K == EKeys::Virtual_Accept || K == EKeys::Gamepad_FaceButton_Bottom)
	{
		if (Nav.IsValidIndex(Focus)) { Nav[Focus].Row->Activate(); }
		return true;
	}
	return false;
}

bool SBRMenu::ClickRow(int32 Index)
{
	if (!Nav.IsValidIndex(Index)) { return false; }
	SetFocus(Index);
	Nav[Index].Row->Activate();
	return true;
}

TSharedPtr<SBRRow> SBRMenu::FindRow(const FString& Sub) const
{
	for (const FNavItem& N : Nav)
	{
		if (N.Row.IsValid() && N.Row->DebugText().Contains(Sub, ESearchCase::IgnoreCase)) { return N.Row; }
	}
	return nullptr;
}

FString SBRMenu::Dump() const
{
	FString S = FString::Printf(TEXT("screen=%d focus=%d rows=%d\n"), static_cast<int32>(Screen), Focus, Nav.Num());
	for (int32 I = 0; I < Nav.Num(); ++I)
	{
		S += FString::Printf(TEXT("  [%d] col%d %s%s%s\n"), I, Nav[I].Col, I == Focus ? TEXT("> ") : TEXT("  "), *Nav[I].Row->DebugText(), Nav[I].Row->IsRowEnabled() ? TEXT("") : TEXT(" (disabled)"));
	}
	return S;
}

void SBRMenu::Tick(const FGeometry& G, const double Now, const float Dt)
{
	SCompoundWidget::Tick(G, Now, Dt);
	if (Fade < 1.f)
	{
		Fade = FMath::Min(1.f, Fade + Dt / 0.22f);
		const float E = 1.f - FMath::Pow(1.f - Fade, 3.f);
		Content->SetColorAndOpacity(FLinearColor(1.f, 1.f, 1.f, E));
		Content->SetRenderTransform(FSlateRenderTransform(FVector2D((1.f - E) * -18.f, 0.f)));
		BackdropHolder->SetColorAndOpacity(FLinearColor(1.f, 1.f, 1.f, E));
	}
}

void SBRMenu::ShowScreen(EBRScreen S, bool bAnimate)
{
	const EBRScreen Prev = Screen;
	Screen = S;
	bBuilding = true;
	ClearNav();
	// W13 UI: leaving a screen stops the voiced lines IT started (never the mission's own lines), closes its views / dialog
	if (Prev != S)
	{
		CampView = ECampView::Normal;
		if (S == EBRScreen::Campaign) { SelChapter = -1; }   // a fresh visit lands on the mission to continue
		if (Conf.On != S) { Conf.bOpen = false; }
		StopScreenLines();
	}
	WantFocus = INDEX_NONE;
	if (Conf.bOpen && Conf.On == S) { BuildConfirm(); }
	else switch (S)
	{
	case EBRScreen::Main: BuildMain(); break;
	case EBRScreen::Modes: BuildModes(); break;
	case EBRScreen::Loadout: if (Prev != EBRScreen::Loadout) { bWorkInit = false; } BuildLoadout(); break;
	case EBRScreen::Humans: BuildHumans(); break;
	case EBRScreen::Settings: BuildSettings(); break;
	case EBRScreen::Controls: BuildControls(); break;
	case EBRScreen::Pause: BuildPause(); break;
	case EBRScreen::Results: BuildResults(); break;
	case EBRScreen::Campaign: BuildCampaign(); break;
	case EBRScreen::Briefing: BuildBriefing(); break;
	case EBRScreen::Debrief: BuildDebrief(); break;
	case EBRScreen::MissionFailed: BuildMissionFailed(); break;
	case EBRScreen::Codex: BuildCodex(); break;
	case EBRScreen::Ending: BuildEnding(); break;
	default: break;
	}
	bBuilding = false;
	Col0Count = CountCol(0);
	// first focus: the selected row of a list screen, else the first enabled row
	int32 First = INDEX_NONE;
	if (Nav.IsValidIndex(WantFocus) && Nav[WantFocus].Row->IsRowEnabled()) { First = WantFocus; }   // W13 UI
	for (int32 I = 0; First == INDEX_NONE && I < Nav.Num(); ++I)
	{
		if (!Nav[I].Row->IsRowEnabled()) { continue; }
		const bool bSel = (S == EBRScreen::Modes && Nav[I].Col == 0 && Nav[I].Tag == SelMode) || (S == EBRScreen::Loadout && Nav[I].Col == 0 && Nav[I].Tag == Slot) ||
		                  (S == EBRScreen::Codex && Nav[I].Col == 0 && Nav[I].Tag == SelCodex);
		if (First == INDEX_NONE || bSel) { First = I; }
		if (bSel || (S != EBRScreen::Modes && S != EBRScreen::Loadout && S != EBRScreen::Codex)) { break; }
	}
	for (int32 I = First + 1; S == EBRScreen::Codex && I < Nav.Num(); ++I)
	{
		if (Nav[I].Col == 0 && Nav[I].Tag == SelCodex && Nav[I].Row->IsRowEnabled()) { First = I; break; }
	}
	Focus = -1;
	if (First != INDEX_NONE)
	{
		bBuilding = true;
		SetFocus(First);
		bBuilding = false;
		if (S == EBRScreen::Humans) { const TArray<FBRModeOption>& H = HumanOpts(); HelpStr = H.IsValidIndex(Nav[First].Tag) ? H[Nav[First].Tag].Help.ToString() : FString(); }
	}
	if (bAnimate)
	{
		Fade = 0.f;
		Content->SetColorAndOpacity(FLinearColor(1.f, 1.f, 1.f, 0.f));
		BackdropHolder->SetColorAndOpacity(FLinearColor(1.f, 1.f, 1.f, 0.f));
	}
	else
	{
		Fade = 1.f;
		Content->SetColorAndOpacity(FLinearColor::White);
		Content->SetRenderTransform(FSlateRenderTransform());
		BackdropHolder->SetColorAndOpacity(FLinearColor::White);
	}
}

/** Re-creates the right-hand detail panel (and its column-1 rows) of the Modes / Loadout screens. */
void SBRMenu::RefreshDetail(bool bKeepFocus)
{
	const bool bOnDetail = Nav.IsValidIndex(Focus) && Nav[Focus].Col == 1;
	const int32 Rel = bOnDetail ? Focus - Col0Count : -1;
	const bool bFocusInList = !bOnDetail;
	for (int32 I = Nav.Num() - 1; I >= 0; --I)
	{
		if (Nav[I].Col == 1) { Nav.RemoveAt(I); }
	}
	bBuilding = true;
	if (Screen == EBRScreen::Modes) { BuildModesDetail(); }
	else if (Screen == EBRScreen::Loadout) { BuildLoadoutDetail(); }
	else if (Screen == EBRScreen::Campaign) { BuildCampaignDetail(); }   // W13 UI
	else if (Screen == EBRScreen::Codex) { BuildCodexDetail(); }
	bBuilding = false;
	if (bOnDetail && bKeepFocus)
	{
		const int32 Want = FMath::Clamp(Col0Count + Rel, Col0Count, FMath::Max(Col0Count, Nav.Num() - 1));
		Focus = -1;
		SetFocus(Want);
	}
	else if (bFocusInList && Nav.IsValidIndex(Focus)) { Nav[Focus].Row->SetFocused(true); }
}

// ─── screens ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRMenu::BuildMain()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	auto Go = [F](EBRScreen S) { return [F, S]() { if (F) { F->Push(S); } }; };

	TSharedRef<SVerticalBox> Col = SNew(SVerticalBox);
	Col->AddSlot().AutoHeight()[TextW(T(TEXT("RANGE  SIMULATOR")), 12, Th.Accent, TEXT("Bold"), 380)];
	Col->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[TextW(T(Th.Title), 66, Th.Text, TEXT("Bold"), 90)];
	Col->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[SNew(SBox).WidthOverride(96.f).HeightOverride(3.f)[SNew(SImage).Image(BRUI::White()).ColorAndOpacity(Th.Accent)]];
	Col->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 46.f)[TextW(T(Th.Subtitle), 14, Th.Dim, TEXT("Regular"), 260)];

	// W13 UI: the MANDATE campaign comes first; "Continue campaign" once there is progress (it opens the next briefing)
	UBRCampaignUi* Cu = Camp();
	const bool bProgress = Cu && Cu->HasProgress();
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 6.f)[Button(0, T(TEXT("Campaign")), [this]() { if (UBRCampaignUi* C = Camp()) { C->bCampaignRoot = false; } if (UBRGameFlowSubsystem* Fl = Owner.Get()) { Fl->Push(EBRScreen::Campaign); } }, true)];
	if (bProgress)
	{
		const FName Next = Cu->ContinueMission();
		const FText Sub = Next.IsNone() ? FText::GetEmpty() : Cu->MissionTitle(Next);
		WantFocus = Nav.Num();
		Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 6.f)[NewRow(0, SBRRow::EKind::Button, T(TEXT("Continue campaign")), Sub, [this, Next]()
		{
			UBRCampaignUi* C = Camp();
			UBRGameFlowSubsystem* Fl = Owner.Get();
			if (!C || !Fl) { return; }
			C->bCampaignRoot = false;
			C->bPrologueShown = true;
			Fl->Push(EBRScreen::Campaign);
			OpenBriefing(Next.IsNone() ? C->ContinueMission() : Next, true);
		}, nullptr, false, false, TAttribute<bool>(!Next.IsNone()))];
	}
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 0.f)[Button(0, T(TEXT("Range modes")), Go(EBRScreen::Modes))];
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 0.f)[Button(0, T(TEXT("Loadout")), Go(EBRScreen::Loadout))];
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 0.f)[Button(0, T(TEXT("Humans")), Go(EBRScreen::Humans))];
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 0.f)[Button(0, T(TEXT("Settings")), Go(EBRScreen::Settings))];
	Col->AddSlot().AutoHeight().Padding(0.f, 0.f, 340.f, 0.f)[Button(0, T(TEXT("Controls")), Go(EBRScreen::Controls))];
	Col->AddSlot().AutoHeight().Padding(0.f, 6.f, 340.f, 0.f)[Button(0, T(TEXT("Quit")), [F]() { if (F) { F->QuitGame(); } }, false, true)];

	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().Padding(FMargin(110.f, 0.f, 0.f, 0.f)).VAlign(VAlign_Center).HAlign(HAlign_Left)
		[
			SNew(SBox).WidthOverride(900.f)[Col]
		]
		+ SOverlay::Slot().Padding(FMargin(110.f, 0.f, 0.f, 38.f)).VAlign(VAlign_Bottom).HAlign(HAlign_Left)
		[
			TextW(T(FString::Printf(TEXT("%s   |   Unreal Engine 5.8   |   built %s"), *Th.Version, ANSI_TO_TCHAR(__DATE__))), 11, Th.Dim, TEXT("Regular"), 80)
		]
		+ SOverlay::Slot().Padding(FMargin(0.f, 0.f, 70.f, 38.f)).VAlign(VAlign_Bottom).HAlign(HAlign_Right)
		[
			TextW(T(TEXT("Up / Down  Navigate      Enter  Select      Esc  Back")), 12, Th.Dim, TEXT("Regular"), 60)
		];
	TSharedRef<SWidget> Wide = SNew(SOverlay)
		+ SOverlay::Slot()[SNew(SBRGradient).From(FLinearColor(0.f, 0.f, 0.f, 0.88f)).To(FLinearColor(0.f, 0.f, 0.f, 0.f))];
	SetContent(Body, Wide);
}

void SBRMenu::BuildModes()
{
	const BRUI::FTheme& Th = BRUI::Get();
	const TArray<FBRModeInfo>& M = Modes();
	UBRGameFlowSubsystem* F = Owner.Get();
	SelMode = M.Num() > 0 ? FMath::Clamp(SelMode, 0, M.Num() - 1) : 0;
	// open on the mode that is playing right now
	if (UBRModeSubsystem* Ms = F ? UBRModeSubsystem::Get(F) : nullptr)
	{
		const FName Act = Ms->GetActiveMode();
		for (int32 I = 0; I < M.Num(); ++I) { if (M[I].Id == Act && !Act.IsNone()) { SelMode = I; } }
	}

	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	SAssignNew(ListScroll, SScrollBox).ScrollBarVisibility(EVisibility::Collapsed) + SScrollBox::Slot()[List];
	if (M.Num() == 0)
	{
		List->AddSlot().AutoHeight()[Wrapped(T(TEXT("No range modes are installed yet.")), 14, Th.Dim)];
	}
	FString LastCat;
	for (int32 I = 0; I < M.Num(); ++I)
	{
		const FString Cat = M[I].Category.ToString();
		if (Cat != LastCat)
		{
			LastCat = Cat;
			List->AddSlot().AutoHeight().Padding(16.f, I == 0 ? 0.f : 18.f, 0.f, 6.f)[Caption(M[I].Category)];
		}
		TSharedRef<SBRRow> R = Button(0, M[I].Name, [this, I]() { SelMode = I; if (Nav.Num() > Col0Count) { Column(1); } }, false, false, true, I, ListScroll);
		R->SetSelected(I == SelMode);
		List->AddSlot().AutoHeight()[R];
	}
	Detail = SNew(SBox);
	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(430.f)[Panel(ListScroll.ToSharedRef(), 0.f, 14.f)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[Panel(Detail.ToSharedRef(), 30.f, 24.f)];
	Col0Count = CountCol(0);
	BuildModesDetail();
	SetContent(Frame(T(TEXT("Select mode")), Body, T(TEXT("Up / Down  Navigate      Left / Right  Change option      Tab  Switch column      Enter  Select      Esc  Back"))),
	           SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.58f)));
}

void SBRMenu::BuildModesDetail()
{
	const BRUI::FTheme& Th = BRUI::Get();
	const TArray<FBRModeInfo>& M = Modes();
	UBRGameFlowSubsystem* F = Owner.Get();
	if (!M.IsValidIndex(SelMode))
	{
		Detail->SetContent(Wrapped(T(TEXT("Modes appear here once the MODES package is installed.")), 15, Th.Dim));
		return;
	}
	const FBRModeInfo Mi = M[SelMode];
	TMap<FName, int32>& Sel = ModeOpt.FindOrAdd(Mi.Id);
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(Mi.Category, true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[TextW(Mi.Name, 38, Th.Text, TEXT("Bold"), 20)];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 14.f)[Wrapped(Mi.Description, 15, Th.Dim)];
	for (int32 O = 0; O < Mi.Options.Num(); ++O)
	{
		const FBRModeOption Opt = Mi.Options[O];
		if (!Sel.Contains(Opt.Key)) { Sel.Add(Opt.Key, FMath::Clamp(Opt.Default, 0, FMath::Max(0, Opt.Values.Num() - 1))); }
		const FName Key = Opt.Key;
		TSharedRef<SBRRow> R = Selector(1, Opt.Label,
			TAttribute<FText>::CreateLambda([this, Opt, Key, Id = Mi.Id]() { const int32* I = ModeOpt.FindOrAdd(Id).Find(Key); return T(OptLabel(Opt, I ? *I : 0)); }),
			[this, Opt, Key, Id = Mi.Id](int32 D) { int32& I = ModeOpt.FindOrAdd(Id).FindOrAdd(Key); Cycle(I, Opt.Values.Num(), D); }, true, O);
		V->AddSlot().AutoHeight()[R];
		if (!Opt.Help.IsEmpty()) { V->AddSlot().AutoHeight().Padding(16.f, 0.f, 0.f, 4.f)[TextW(Opt.Help, 12, Th.Dim)]; }
	}
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 6.f)[Caption(T(TEXT("Briefing")))];
	TSharedRef<SScrollBox> Brief = SNew(SScrollBox).ScrollBarVisibility(EVisibility::Collapsed);
	Brief->AddSlot()[Wrapped(Mi.Briefing, 14, FMath::Lerp(Th.Dim, Th.Text, 0.55f))];
	V->AddSlot().FillHeight(1.f)[Brief];

	if (Mi.SuggestedGuns.Num() > 0)
	{
		FString Names;
		for (const FName& G : Mi.SuggestedGuns)
		{
			const FBRGunInfo* Gi = GunById(G);
			Names += (Names.IsEmpty() ? TEXT("") : TEXT("   /   ")) + (Gi ? Gi->Name.ToString() : G.ToString());
		}
		V->AddSlot().AutoHeight().Padding(0.f, 12.f, 0.f, 4.f)[Caption(T(TEXT("Suggested guns")))];
		V->AddSlot().AutoHeight()[TextW(T(Names), 14, Th.Text, TEXT("Bold"))];
		V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[Button(1, T(TEXT("Open loadout")), [F]() { if (F) { F->Push(EBRScreen::Loadout); } }, false, false, true, 100)];
	}
	const FName Id = Mi.Id;
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Button(1, T(TEXT("Start")), [this, Id, F]()
	{
		TMap<FName, int32>& S = ModeOpt.FindOrAdd(Id);
		const TArray<FBRModeInfo>& Ms = Modes();
		TMap<FName, FString> Out;
		for (const FBRModeInfo& Mi2 : Ms)
		{
			if (Mi2.Id != Id) { continue; }
			for (const FBRModeOption& O : Mi2.Options)
			{
				const int32* I = S.Find(O.Key);
				if (I && O.Values.IsValidIndex(*I)) { Out.Add(O.Key, O.Values[*I]); }
			}
		}
		UBRModeSubsystem* Ms2 = F ? UBRModeSubsystem::Get(F) : nullptr;
		if (Ms2 && Ms2->StartMode(Id, Out)) { F->CloseMenu(); }
		else if (F && F->IsDemo()) { F->CloseMenu(); }
		else if (F) { F->Toast(T(TEXT("This mode could not be started")), 3.f); }
	}, true, false, TAttribute<bool>(Modes().Num() > 0), 101)];
	Detail->SetContent(V);
}

void SBRMenu::BuildLoadout()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	const TArray<FBRGunInfo>& G = Guns();
	if (!bWorkInit)
	{
		bWorkInit = true;
		Work = FBRLoadout();
		if (UBRLoadoutSubsystem* L = F ? UBRLoadoutSubsystem::Get(F) : nullptr) { Work = L->GetLoadout(); }
		if (Work.Slots.Num() == 0)
		{
			for (int32 I = 0; I < FMath::Min(4, G.Num()); ++I) { FBRLoadoutSlot S; S.Gun = G[I].Id; Work.Slots.Add(S); }
		}
		while (Work.Slots.Num() < 4) { Work.Slots.Add(FBRLoadoutSlot()); }
		Work.Slots.SetNum(4);
		Slot = FMath::Clamp(Slot, 0, 3);
	}
	TSharedRef<SVerticalBox> List = SNew(SVerticalBox);
	List->AddSlot().AutoHeight().Padding(16.f, 0.f, 0.f, 8.f)[Caption(T(TEXT("Slots  (keys 1-4)")))];
	for (int32 I = 0; I < 4; ++I)
	{
		TSharedRef<SBRRow> R = NewRow(0, SBRRow::EKind::Button, T(FString::Printf(TEXT("Slot %d"), I + 1)),
			TAttribute<FText>::CreateLambda([this, I]() { const FBRGunInfo* Gi = GunById(Work.Slots[I].Gun); return Gi ? Gi->Name : T(TEXT("empty")); }),
			[this]() { if (Nav.Num() > Col0Count) { Column(1); } }, nullptr, false, false, true, I, nullptr);
		R->SetSelected(I == Slot);
		List->AddSlot().AutoHeight()[R];
	}
	List->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
	List->AddSlot().AutoHeight().Padding(16.f, 0.f, 16.f, 0.f)[Wrapped(T(TEXT("Slot 1 always carries a gun. Apply stores the loadout and equips it now.")), 12, Th.Dim)];
	Detail = SNew(SBox);
	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(430.f)[Panel(List, 0.f, 18.f)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[Panel(Detail.ToSharedRef(), 30.f, 24.f)];
	Col0Count = CountCol(0);
	BuildLoadoutDetail();
	SetContent(Frame(T(TEXT("Loadout")), Body, T(TEXT("Up / Down  Navigate      Left / Right  Change      Tab  Switch column      Enter  Select      Esc  Back"))),
	           SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.58f)));
}

void SBRMenu::BuildLoadoutDetail()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	const TArray<FBRGunInfo>& Gs = Guns();
	if (Gs.Num() == 0)
	{
		Detail->SetContent(Wrapped(T(TEXT("The gun catalogue appears here once the ARMORY package is installed.")), 15, Th.Dim));
		return;
	}
	const int32 S = Slot;
	// gun choices for this slot: slot 1 cannot be empty
	auto GunIndex = [this, S]() -> int32   // 0 = empty (slots 2-4), else 1 + index
	{
		const TArray<FBRGunInfo>& G = Guns();
		for (int32 I = 0; I < G.Num(); ++I) { if (G[I].Id == Work.Slots[S].Gun) { return S == 0 ? I : I + 1; } }
		return 0;
	};
	if (S == 0 && !GunById(Work.Slots[0].Gun)) { Work.Slots[0].Gun = Gs[0].Id; }

	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(T(FString::Printf(TEXT("Slot %d"), S + 1)), true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 12.f)
	[
		SNew(STextBlock).Font(BRUI::Font(TEXT("Bold"), 36, 20)).ColorAndOpacity(Th.Text)
		.Text_Lambda([this, S]() { const FBRGunInfo* Gi = GunById(Work.Slots[S].Gun); return Gi ? Gi->Name : T(TEXT("Empty slot")); })
	];

	// gun selector
	V->AddSlot().AutoHeight()[Selector(1, T(TEXT("Gun")),
		TAttribute<FText>::CreateLambda([this, GunIndex, S]()
		{
			const int32 I = GunIndex();
			if (S != 0 && I == 0) { return T(TEXT("Empty")); }
			const TArray<FBRGunInfo>& G = Guns();
			const int32 Gi = S == 0 ? I : I - 1;
			return G.IsValidIndex(Gi) ? G[Gi].Name : FText::GetEmpty();
		}),
		[this, GunIndex, S](int32 D)
		{
			const TArray<FBRGunInfo>& G = Guns();
			int32 I = GunIndex();
			const int32 N = G.Num() + (S == 0 ? 0 : 1);
			Cycle(I, N, D);
			const int32 Gi = S == 0 ? I : I - 1;
			FBRLoadoutSlot NewSlot;
			if (G.IsValidIndex(Gi)) { NewSlot.Gun = G[Gi].Id; }
			Work.Slots[S] = NewSlot;
			RefreshDetail(true);
		}, true, 0)];

	const FBRGunInfo* Gun = GunById(Work.Slots[S].Gun);
	const bool bHas = Gun != nullptr;
	if (Gun)
	{
		const FBRGunInfo GCopy = *Gun;
		auto Find = [](const TArray<FName>& Arr, FName V) { const int32 I = Arr.IndexOfByKey(V); return I == INDEX_NONE ? 0 : I; };
		V->AddSlot().AutoHeight()[Selector(1, T(TEXT("Optic")),
			TAttribute<FText>::CreateLambda([this, GCopy, S, Find]() { const int32 I = Find(GCopy.Optics, Work.Slots[S].Optic); return GCopy.OpticNames.IsValidIndex(I) ? GCopy.OpticNames[I] : (GCopy.Optics.IsValidIndex(I) ? T(GCopy.Optics[I].ToString()) : T(TEXT("Default"))); }),
			[this, GCopy, S, Find](int32 D) { int32 I = Find(GCopy.Optics, Work.Slots[S].Optic); Cycle(I, GCopy.Optics.Num(), D); if (GCopy.Optics.IsValidIndex(I)) { Work.Slots[S].Optic = GCopy.Optics[I]; } },
			GCopy.Optics.Num() > 1, 1)];
		V->AddSlot().AutoHeight()[Selector(1, T(TEXT("Ammo")),
			TAttribute<FText>::CreateLambda([this, GCopy, S, Find]() { const int32 I = Find(GCopy.Ammo, Work.Slots[S].Ammo); return GCopy.AmmoNames.IsValidIndex(I) ? GCopy.AmmoNames[I] : (GCopy.Ammo.IsValidIndex(I) ? T(GCopy.Ammo[I].ToString()) : T(TEXT("Default"))); }),
			[this, GCopy, S, Find](int32 D) { int32 I = Find(GCopy.Ammo, Work.Slots[S].Ammo); Cycle(I, GCopy.Ammo.Num(), D); if (GCopy.Ammo.IsValidIndex(I)) { Work.Slots[S].Ammo = GCopy.Ammo[I]; } },
			GCopy.Ammo.Num() > 1, 2)];
		V->AddSlot().AutoHeight()[Selector(1, T(TEXT("Zero range")),
			TAttribute<FText>::CreateLambda([this, GCopy, S]()
			{
				const int32 I = Work.Slots[S].ZeroM > 0 ? GCopy.ZeroRangesM.IndexOfByKey(Work.Slots[S].ZeroM) : 0;
				if (!GCopy.ZeroRangesM.IsValidIndex(I)) { return T(TEXT("Default")); }
				UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(Owner.Get());
				const bool bMetric = !St || St->GetSettings().bMetricUnits;
				const int32 M = GCopy.ZeroRangesM[I];
				return T(bMetric ? FString::Printf(TEXT("%d m"), M) : FString::Printf(TEXT("%d yd"), FMath::RoundToInt(M * 1.0936f)));
			}),
			[this, GCopy, S](int32 D)
			{
				int32 I = Work.Slots[S].ZeroM > 0 ? GCopy.ZeroRangesM.IndexOfByKey(Work.Slots[S].ZeroM) : 0;
				if (I == INDEX_NONE) { I = 0; }
				Cycle(I, GCopy.ZeroRangesM.Num(), D);
				if (GCopy.ZeroRangesM.IsValidIndex(I)) { Work.Slots[S].ZeroM = GCopy.ZeroRangesM[I]; }
			},
			GCopy.ZeroRangesM.Num() > 1, 3)];

		V->AddSlot().AutoHeight().Padding(0.f, 16.f, 0.f, 6.f)[HLine(Th.Line)];
		V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 4.f)[TextW(GCopy.Calibre, 15, Th.Accent, TEXT("Bold"), 40)];
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Wrapped(GCopy.Description, 14, Th.Dim)];
		TSharedRef<SVerticalBox> Stats = SNew(SVerticalBox);
		for (const FBRHudLine& L : GCopy.Stats) { Stats->AddSlot().AutoHeight().Padding(0.f, 3.f)[KV(L.Label, L.Value, L.Color == FLinearColor::White ? Th.Text : L.Color)]; }
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 80.f, 0.f)[Stats];
	}
	else
	{
		V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Wrapped(T(TEXT("This slot is empty. Choose a gun above to fill it.")), 14, Th.Dim)];
	}
	V->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
	V->AddSlot().AutoHeight()[Button(1, T(TEXT("Apply loadout")), [this, F]()
	{
		FBRLoadout Out;
		for (const FBRLoadoutSlot& Sl : Work.Slots) { if (!Sl.Gun.IsNone()) { Out.Slots.Add(Sl); } }
		UBRLoadoutSubsystem* L = F ? UBRLoadoutSubsystem::Get(F) : nullptr;
		if (L) { L->SetLoadout(Out); }
		if (F) { F->Toast(T(L ? TEXT("Loadout applied") : TEXT("Loadout not available yet")), 2.5f); }
	}, true, false, true, 100)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)[Button(1, T(TEXT("Revert changes")), [this]() { bWorkInit = false; ShowScreen(EBRScreen::Loadout, false); }, false, false, true, 101)];
	(void)bHas;
	Detail->SetContent(V);
}

void SBRMenu::BuildHumans()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	const TArray<FBRModeOption>& H = HumanOpts();
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(T(TEXT("Human targets")), true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 16.f)[TextW(T(TEXT("Set up the people on the range")), 30, Th.Text, TEXT("Bold"), 10)];
	if (H.Num() == 0) { V->AddSlot().AutoHeight()[Wrapped(T(TEXT("Human target options appear here once the MODES package is installed.")), 15, Th.Dim)]; }
	for (int32 O = 0; O < H.Num(); ++O)
	{
		const FBRModeOption Opt = H[O];
		if (!HumanOpt.Contains(Opt.Key)) { HumanOpt.Add(Opt.Key, FMath::Clamp(Opt.Default, 0, FMath::Max(0, Opt.Values.Num() - 1))); }
		const FName Key = Opt.Key;
		V->AddSlot().AutoHeight()[Selector(0, Opt.Label,
			TAttribute<FText>::CreateLambda([this, Opt, Key]() { const int32* I = HumanOpt.Find(Key); return T(OptLabel(Opt, I ? *I : 0)); }),
			[this, Opt, Key](int32 D) { int32& I = HumanOpt.FindOrAdd(Key); Cycle(I, Opt.Values.Num(), D); }, true, O)];
	}
	V->AddSlot().FillHeight(1.f)[SNew(SSpacer)];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Apply")), [this, F]()
	{
		TMap<FName, FString> Out;
		for (const FBRModeOption& O : HumanOpts())
		{
			const int32* I = HumanOpt.Find(O.Key);
			if (I && O.Values.IsValidIndex(*I)) { Out.Add(O.Key, O.Values[*I]); }
		}
		UBRModeSubsystem* Ms = F ? UBRModeSubsystem::Get(F) : nullptr;
		if (Ms) { Ms->ApplyHumans(Out); }
		if (F) { F->Toast(T(Ms ? TEXT("Human targets updated") : TEXT("Human targets not available yet")), 2.5f); }
	}, true, false, TAttribute<bool>(H.Num() > 0))];

	TSharedRef<SVerticalBox> R = SNew(SVerticalBox);
	R->AddSlot().AutoHeight()[Caption(T(TEXT("About")))];
	R->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 14.f)[Wrapped(T(TEXT("Human targets are generated fictional adults. They react to hits with realistic wound ballistics, blood loss and collapse. They never represent real people.")), 14, Th.Dim)];
	R->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 6.f)[HLine(Th.Line)];
	R->AddSlot().AutoHeight().Padding(0.f, 12.f, 0.f, 6.f)[Caption(T(TEXT("Selected option")), true)];
	R->AddSlot().AutoHeight()[SNew(STextBlock).Font(BRUI::Font(TEXT("Regular"), 14)).ColorAndOpacity(Th.Text).AutoWrapText(true).Text_Lambda([this]() { return T(HelpStr); })];

	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(700.f)[Panel(V, 30.f, 24.f)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[SNew(SBox).MaxDesiredHeight(360.f)[Panel(R, 30.f, 24.f)]];
	SetContent(Frame(T(TEXT("Humans")), Body, T(TEXT("Up / Down  Navigate      Left / Right  Change      Enter  Select      Esc  Back"))),
	           SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.58f)));
}

void SBRMenu::BuildSettings()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRSettingsSubsystem* St = UBRSettingsSubsystem::Get(Owner.Get());
	WorkSettings = St ? St->GetSettings() : FBRSettings();
	// display (resolution / window mode / vsync): pending until "Apply display"
	{
		UGameUserSettings* Gus = GEngine ? GEngine->GetGameUserSettings() : nullptr;
		DispRes = Gus ? Gus->GetScreenResolution() : FIntPoint(1920, 1080);
		DispMode = Gus ? static_cast<int32>(Gus->GetFullscreenMode()) : 1;
		bDispVSync = Gus ? Gus->IsVSyncEnabled() : false;
		bDispPending = false;
		FDisplayMetrics Dm;
		FDisplayMetrics::RebuildDisplayMetrics(Dm);
		const int32 MaxW = FMath::Max(1280, Dm.PrimaryDisplayWidth), MaxH = FMath::Max(720, Dm.PrimaryDisplayHeight);
		ResList.Reset();
		const FIntPoint Cand[] = {FIntPoint(1280, 720), FIntPoint(1600, 900), FIntPoint(1920, 1080), FIntPoint(2560, 1080), FIntPoint(2560, 1440), FIntPoint(3440, 1440), FIntPoint(3840, 2160)};
		for (const FIntPoint& C : Cand) { if (C.X <= MaxW && C.Y <= MaxH) { ResList.Add(C); } }
		ResList.AddUnique(DispRes);
		ResList.Sort([](const FIntPoint& A, const FIntPoint& B) { return A.X * A.Y < B.X * B.Y; });
	}
	SAssignNew(ListScroll, SScrollBox).ScrollBarVisibility(EVisibility::Collapsed);
	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	ListScroll->AddSlot()[V];
	auto Commit = [this]() { if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(Owner.Get())) { S->SetSettings(WorkSettings); } };
	auto Head = [&](const TCHAR* Name) { V->AddSlot().AutoHeight().Padding(16.f, 18.f, 0.f, 6.f)[Caption(T(Name), true)]; };
	auto Row = [&](const TCHAR* Label, TAttribute<FText> Val, TFunction<void(int32)> Adj, TAttribute<bool> En = true)
	{
		V->AddSlot().AutoHeight()[Selector(0, T(Label), Val, Adj, En, -1, ListScroll)];
	};
	auto OnOff = [](bool b) { return T(b ? TEXT("On") : TEXT("Off")); };
	auto Pct = [](float v) { return T(FString::Printf(TEXT("%d %%"), FMath::RoundToInt(v * 100.f))); };

	Head(TEXT("Controls"));
	Row(TEXT("Mouse sensitivity"), TAttribute<FText>::CreateLambda([this]() { return T(FString::Printf(TEXT("%.2f x"), WorkSettings.MouseSensitivity)); }),
		[this, Commit](int32 D) { WorkSettings.MouseSensitivity = FMath::Clamp(FMath::RoundToFloat((WorkSettings.MouseSensitivity + D * 0.05f) * 100.f) / 100.f, 0.1f, 5.f); Commit(); });
	Row(TEXT("Aim-down-sights sensitivity"), TAttribute<FText>::CreateLambda([this]() { return T(FString::Printf(TEXT("%.2f x"), WorkSettings.AdsSensitivity)); }),
		[this, Commit](int32 D) { WorkSettings.AdsSensitivity = FMath::Clamp(FMath::RoundToFloat((WorkSettings.AdsSensitivity + D * 0.05f) * 100.f) / 100.f, 0.1f, 3.f); Commit(); });
	Row(TEXT("Invert Y axis"), TAttribute<FText>::CreateLambda([this, OnOff]() { return OnOff(WorkSettings.bInvertY); }), [this, Commit](int32) { WorkSettings.bInvertY = !WorkSettings.bInvertY; Commit(); });
	Row(TEXT("Field of view"), TAttribute<FText>::CreateLambda([this]() { return T(FString::Printf(TEXT("%d°"), FMath::RoundToInt(WorkSettings.FovDeg))); }),
		[this, Commit](int32 D) { WorkSettings.FovDeg = FMath::Clamp(FMath::RoundToFloat(WorkSettings.FovDeg + D * 5.f), 60.f, 120.f); Commit(); });

	Head(TEXT("Display"));
	Row(TEXT("Graphics quality"), TAttribute<FText>::CreateLambda([this]()
		{
			static const TCHAR* N[] = {TEXT("Automatic (adaptive)"), TEXT("Medium"), TEXT("High"), TEXT("Epic"), TEXT("Cinematic")};
			return T(N[FMath::Clamp(WorkSettings.Quality + 1, 0, 4)]);
		}),
		[this, Commit](int32 D) { int32 I = WorkSettings.Quality + 1; Cycle(I, 5, D); WorkSettings.Quality = I - 1; Commit(); });
	Row(TEXT("Resolution"), TAttribute<FText>::CreateLambda([this]() { return T(FString::Printf(TEXT("%d x %d"), DispRes.X, DispRes.Y)); }),
		[this](int32 D) { int32 I = ResList.IndexOfByKey(DispRes); if (I == INDEX_NONE) { I = 0; } Cycle(I, ResList.Num(), D); DispRes = ResList[I]; bDispPending = true; });
	Row(TEXT("Window mode"), TAttribute<FText>::CreateLambda([this]()
		{
			static const TCHAR* N[] = {TEXT("Fullscreen"), TEXT("Borderless window"), TEXT("Windowed")};
			return T(N[FMath::Clamp(DispMode, 0, 2)]);
		}),
		[this](int32 D) { Cycle(DispMode, 3, D); bDispPending = true; });
	Row(TEXT("Vertical sync"), TAttribute<FText>::CreateLambda([this, OnOff]() { return OnOff(bDispVSync); }), [this](int32) { bDispVSync = !bDispVSync; bDispPending = true; });
	V->AddSlot().AutoHeight()[NewRow(0, SBRRow::EKind::Button, T(TEXT("Apply display settings")), TAttribute<FText>::CreateLambda([this]() { return T(bDispPending ? TEXT("pending changes") : TEXT("up to date")); }),
		[this]()
		{
			if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(Owner.Get()))
			{
				UBRSettingsSubsystem::FDisplayPrefs P;
				P.ResX = DispRes.X; P.ResY = DispRes.Y; P.WindowMode = DispMode; P.VSync = bDispVSync ? 1 : 0;
				S->SetDisplay(P);
			}
			bDispPending = false;
		}, nullptr, false, false, TAttribute<bool>::CreateLambda([this]() { return bDispPending; }), -1, ListScroll)];
	Row(TEXT("Show FPS counter"), TAttribute<FText>::CreateLambda([this, OnOff]() { return OnOff(WorkSettings.bShowFps); }), [this, Commit](int32) { WorkSettings.bShowFps = !WorkSettings.bShowFps; Commit(); });
	Row(TEXT("Shot card and dope panels"), TAttribute<FText>::CreateLambda([this, OnOff]() { return OnOff(WorkSettings.bShowShotCard); }), [this, Commit](int32) { WorkSettings.bShowShotCard = !WorkSettings.bShowShotCard; Commit(); });
	Row(TEXT("Units"), TAttribute<FText>::CreateLambda([this]() { return T(WorkSettings.bMetricUnits ? TEXT("Metric (m, m/s)") : TEXT("Imperial (yd, fps)")); }),
		[this, Commit](int32) { WorkSettings.bMetricUnits = !WorkSettings.bMetricUnits; Commit(); });

	Head(TEXT("Audio"));
	Row(TEXT("Master volume"), TAttribute<FText>::CreateLambda([this, Pct]() { return Pct(WorkSettings.MasterVolume); }),
		[this, Commit](int32 D) { WorkSettings.MasterVolume = FMath::Clamp(FMath::RoundToFloat((WorkSettings.MasterVolume + D * 0.05f) * 20.f) / 20.f, 0.f, 1.f); Commit(); });
	Row(TEXT("Effects volume"), TAttribute<FText>::CreateLambda([this, Pct]() { return Pct(WorkSettings.EffectsVolume); }),
		[this, Commit](int32 D) { WorkSettings.EffectsVolume = FMath::Clamp(FMath::RoundToFloat((WorkSettings.EffectsVolume + D * 0.05f) * 20.f) / 20.f, 0.f, 1.f); Commit(); });
	// W13 UI: campaign dialogue / radio volume (applied through the dialogue sound class, ui.json campaign.voiceClass) and subtitles
	Row(TEXT("Voice and radio volume"), TAttribute<FText>::CreateLambda([this, Pct]() { return Pct(WorkSettings.VoiceVolume); }),
		[this, Commit](int32 D) { WorkSettings.VoiceVolume = FMath::Clamp(FMath::RoundToFloat((WorkSettings.VoiceVolume + D * 0.05f) * 20.f) / 20.f, 0.f, 1.f); Commit(); });
	Row(TEXT("Subtitles"), TAttribute<FText>::CreateLambda([this, OnOff]() { return OnOff(WorkSettings.bSubtitles); }), [this, Commit](int32) { WorkSettings.bSubtitles = !WorkSettings.bSubtitles; Commit(); });

	Head(TEXT("Content"));
	Row(TEXT("Blood and gore"), TAttribute<FText>::CreateLambda([this]()
		{
			static const TCHAR* N[] = {TEXT("Off"), TEXT("Blood only"), TEXT("Full")};
			return T(N[FMath::Clamp(WorkSettings.GoreLevel, 0, 2)]);
		}),
		[this, Commit](int32 D) { Cycle(WorkSettings.GoreLevel, 3, D); Commit(); });
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)[Button(0, T(TEXT("Reset to defaults")), [this]()
	{
		if (UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(Owner.Get())) { S->ResetToDefaults(); }
		ShowScreen(EBRScreen::Settings, false);
	}, false, false, true, -1, ListScroll)];

	TSharedRef<SWidget> Body = SNew(SBox).WidthOverride(980.f)[Panel(ListScroll.ToSharedRef(), 10.f, 12.f)];
	SetContent(Frame(T(TEXT("Settings")), Body, T(TEXT("Up / Down  Navigate      Left / Right  Change      Changes are saved automatically      Esc  Back"))),
	           SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.58f)));
}

void SBRMenu::BuildControls()
{
	const BRUI::FTheme& Th = BRUI::Get();
	struct FKeyRef { const TCHAR* Keys; const TCHAR* Desc; };
	auto Table = [&](const TCHAR* Title, const TArray<FKeyRef>& Rows)
	{
		TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
		V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Caption(T(Title), true)];
		for (const FKeyRef& R : Rows)
		{
			V->AddSlot().AutoHeight().Padding(0.f, 4.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(236.f)[Chips(R.Keys)]]
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[Wrapped(T(R.Desc), 14, Th.Text)]
			];
		}
		return Panel(V, 28.f, 22.f);
	};
	FString ChatKey = TEXT("Shift + C");
	if (UBRAskSubsystem* A = UBRAskSubsystem::Get(Owner.Get())) { ChatKey = A->GetOpenKeyLabel().Replace(TEXT("+"), TEXT(" + ")).Replace(TEXT("  "), TEXT(" ")); }
	const FString ChatSpec = ChatKey;
	TArray<FKeyRef> Left = {
		{TEXT("W A S D"), TEXT("Move")},
		{TEXT("Shift + W"), TEXT("Sprint")},
		{TEXT("Ctrl / C"), TEXT("Crouch")},
		{TEXT("Space"), TEXT("Jump (not while aiming)")},
		{TEXT("Mouse"), TEXT("Look")},
		{TEXT("Left Mouse"), TEXT("Fire")},
		{TEXT("Right Mouse"), TEXT("Aim down sights (hold)")},
		{TEXT("R"), TEXT("Reload")},
		{TEXT("Middle Mouse / Y"), TEXT("Verbal command (campaign): \"Protective Service! Drop the weapon!\" Again within 2 s: hands up, get down")},   // W13 UI
		{TEXT("1 2 3 4"), TEXT("Switch weapon: gun in loadout slot 1 to 4 (default 1 pistol, 2 M700, 3 AR-15, 4 M82)")},   // W12 SWEEP: was "2 AR-15, 3 M700" (the stock loadout is p17, m700, ar15, m82)
		{TEXT("5"), TEXT("Katana (draw / sheathe)")},
		{TEXT("Wheel"), TEXT("Previous / next gun (zooms the scope while aiming)")},
		{TEXT("+ / -"), TEXT("Scope zoom (also PgUp / PgDn)")},
		{TEXT("Up Down"), TEXT("Elevation turret, 0.1 mil per press")},
		{TEXT("Left Right"), TEXT("Windage turret, 0.1 mil per press")},
		{TEXT("Z"), TEXT("Return the turrets to zero")},
	};
	TArray<FKeyRef> Right = {
		{TEXT("V"), TEXT("Scope view: through the lens / full screen")},
		{TEXT("I"), TEXT("Reticle illumination")},
		{TEXT("J"), TEXT("Show / hide the arms")},
		{TEXT("T"), TEXT("Bullet trajectory trace")},
		{TEXT("G"), TEXT("Wind on / off")},
		{TEXT("N"), TEXT("Dispersion and sway on / off")},
		{TEXT("H"), TEXT("Reset the range (modes may use H, see the briefing)")},
		{TEXT(", / ."), TEXT("Previous / next time of day")},
		{TEXT("F1"), TEXT("Debug HUD")},
		{TEXT("F2"), TEXT("This controls screen")},
		{TEXT("F5"), TEXT("Third person / first person")},
		{TEXT("B"), TEXT("Swap shoulder (third person)")},
		{TEXT("Esc"), TEXT("Pause menu / back")},
	};
	TArray<FKeyRef> Katana = {
		{TEXT("5"), TEXT("Draw / sheathe the katana (1 2 3 4 go back to the guns)")},
		{TEXT("Left Mouse"), TEXT("Slash: click = a quick cut, the way the mouse just moved (no motion: alternating diagonals)")},
		{TEXT("Hold LMB"), TEXT("Aimed cut: hold, move the mouse toward a side, release to cut (kesa / yoko / kiri-age / shomen)")},
		{TEXT("F"), TEXT("Thrust (tsuki)")},
		{TEXT("Right Mouse"), TEXT("Guard / parry (hold); frees a stuck blade")},
		{TEXT("S"), TEXT("Free a blade stuck in wood or bone (or pull the mouse back)")},
	};
	TSharedRef<SVerticalBox> LV = SNew(SVerticalBox);   // W13 UI: the Assistant panel moved under this column (the right one overflowed at 1600x900)
	LV->AddSlot().AutoHeight()[Table(TEXT("Move, aim and shoot"), Left)];
	TSharedRef<SWidget> L = LV;
	TArray<FKeyRef> Right2 = Right;
	TSharedRef<SVerticalBox> RV = SNew(SVerticalBox);
	RV->AddSlot().AutoHeight()[Table(TEXT("Optics, ballistics and range"), Right2)];
	RV->AddSlot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)[Table(TEXT("Katana"), Katana)];
	{
		TSharedRef<SVerticalBox> C = SNew(SVerticalBox);
		C->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 10.f)[Caption(T(TEXT("Assistant")), true)];
		C->AddSlot().AutoHeight().Padding(0.f, 4.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(236.f)[Chips(ChatSpec)]]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[Wrapped(T(TEXT("Range assistant (F6 changes model, Esc closes)")), 14, Th.Text)]
		];
		LV->AddSlot().AutoHeight().Padding(0.f, 16.f, 0.f, 0.f)[Panel(C, 28.f, 22.f)];
	}
	TSharedRef<SWidget> Body = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f)[L]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(18.f, 0.f, 0.f, 0.f)[RV];
	SetContent(Frame(T(TEXT("Controls")), Body, T(TEXT("Esc  Back"))), SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.58f)));
}

void SBRMenu::BuildPause()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	UBRModeSubsystem* Ms = F ? UBRModeSubsystem::Get(F) : nullptr;
	const FName Act = Ms ? Ms->GetActiveMode() : NAME_None;
	const bool bActive = !Act.IsNone();
	auto Go = [F](EBRScreen S) { return [F, S]() { if (F) { F->Push(S); } }; };
	if (UBRCampaignUi* Cu = Camp(); Cu && (Cu->IsCampaignActive() || Act == FName(TEXT("campaign"))))   // W13 UI: the campaign's own pause menu
	{
		BuildCampaignPause();
		return;
	}

	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(T(TEXT("Paused")), true)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 4.f)[TextW(T(TEXT("Ballistic Range")), 34, Th.Text, TEXT("Bold"), 30)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 20.f)[TextW(bActive ? FText::Format(T(TEXT("Mode: {0}")), ModeName(Act)) : T(TEXT("No mode running")), 14, Th.Dim)];
	V->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 8.f)[Button(0, T(TEXT("Resume")), [F]() { if (F) { F->CloseMenu(); } }, true)];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Restart mode")), [F, Ms]() { if (Ms) { Ms->RestartMode(); } if (F) { F->CloseMenu(); } }, false, false, bActive)];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("End run and show results")), [F, Ms]() { if (Ms) { Ms->EndMode(true); } if (F && F->GetScreen() == EBRScreen::Pause) { F->CloseMenu(); } }, false, false, bActive)];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Button(0, T(TEXT("Change mode")), Go(EBRScreen::Modes))];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Loadout")), Go(EBRScreen::Loadout))];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Humans")), Go(EBRScreen::Humans))];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Settings")), Go(EBRScreen::Settings))];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Controls")), Go(EBRScreen::Controls))];
	V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Button(0, T(TEXT("Main menu")), [F]() { if (F) { F->GoMainMenu(); } })];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Quit game")), [F]() { if (F) { F->QuitGame(); } }, false, true)];

	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Center).Padding(FMargin(110.f, 0.f, 0.f, 0.f))[SNew(SBox).WidthOverride(500.f)[Panel(V, 30.f, 26.f)]]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 38.f))[TextW(T(TEXT("Up / Down  Navigate      Enter  Select      Esc  Resume")), 12, Th.Dim, TEXT("Regular"), 60)];
	SetContent(Body, SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.50f)));
}

void SBRMenu::BuildResults()
{
	const BRUI::FTheme& Th = BRUI::Get();
	UBRGameFlowSubsystem* F = Owner.Get();
	FBRModeResult R = F ? F->GetLastResult() : FBRModeResult();
	if (F && F->IsDemo() && R.Title.IsEmpty())
	{
		R.Title = T(TEXT("Bill Drill  -  7 m"));
		R.ScoreText = T(TEXT("Hit factor 6.21"));
		R.bNewBest = true;
		R.BestText = T(TEXT("Previous best 5.84"));
		auto Ln = [](const TCHAR* A, const TCHAR* B) { FBRHudLine X; X.Label = FText::FromString(A); X.Value = FText::FromString(B); return X; };
		R.Lines = {Ln(TEXT("Total time"), TEXT("1.93 s")), Ln(TEXT("Splits"), TEXT("0.21  0.19  0.20  0.22  0.20")), Ln(TEXT("Hits"), TEXT("6 / 6")), Ln(TEXT("Points"), TEXT("30 (6 Alpha)")), Ln(TEXT("Accuracy"), TEXT("100 %"))};
	}
	UBRModeSubsystem* Ms = F ? UBRModeSubsystem::Get(F) : nullptr;
	const FText ScoreT = !R.ScoreText.IsEmpty() ? R.ScoreText : T(FString::Printf(TEXT("%.2f"), R.Score));

	TSharedRef<SVerticalBox> V = SNew(SVerticalBox);
	V->AddSlot().AutoHeight()[Caption(T(R.bPassed ? TEXT("Run complete") : TEXT("Run failed")), R.bPassed)];
	V->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 12.f)[TextW(R.Title.IsEmpty() ? ModeName(R.ModeId) : R.Title, 26, Th.Text, TEXT("Bold"), 20)];
	V->AddSlot().AutoHeight()[TextW(ScoreT, ScoreT.ToString().Len() > 7 ? 46 : 76, R.bPassed ? Th.Accent : Th.Danger, TEXT("Bold"), 10)];
	if (R.bNewBest || !R.BestText.IsEmpty())
	{
		TSharedRef<SHorizontalBox> Best = SNew(SHorizontalBox);
		if (R.bNewBest)
		{
			Best->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 12.f, 0.f)
			[
				SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(Th.Accent).Padding(FMargin(10.f, 3.f))[TextW(T(TEXT("NEW BEST")), 12, FLinearColor(0.02f, 0.02f, 0.02f, 1.f), TEXT("Bold"), 160)]
			];
		}
		Best->AddSlot().AutoWidth().VAlign(VAlign_Center)[TextW(R.BestText, 14, Th.Dim)];
		V->AddSlot().AutoHeight().Padding(0.f, 8.f, 0.f, 0.f)[Best];
	}
	V->AddSlot().AutoHeight().Padding(0.f, 18.f, 0.f, 10.f)[HLine(Th.Line)];
	for (const FBRHudLine& L : R.Lines)
	{
		V->AddSlot().AutoHeight().Padding(0.f, 4.f)[KV(L.Label, L.Value, L.Color == FLinearColor::White ? Th.Text : L.Color)];
	}
	V->AddSlot().AutoHeight().Padding(0.f, 22.f, 0.f, 0.f)[HLine(Th.Line)];
	V->AddSlot().AutoHeight().Padding(0.f, 14.f, 0.f, 6.f)[Button(0, T(TEXT("Retry")), [F, Ms]() { if (Ms) { Ms->RestartMode(); } if (F) { F->CloseMenu(); } }, true)];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Change mode")), [F]() { if (F) { F->Push(EBRScreen::Modes); } })];
	V->AddSlot().AutoHeight()[Button(0, T(TEXT("Main menu")), [F]() { if (F) { F->GoMainMenu(); } })];

	TSharedRef<SWidget> Body = SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)[SNew(SBox).WidthOverride(640.f)[Panel(V, 40.f, 32.f)]]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.f, 0.f, 70.f, 38.f))[TextW(T(TEXT("Up / Down  Navigate      Enter  Select")), 12, Th.Dim, TEXT("Regular"), 60)];
	SetContent(Body, SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.f, 0.f, 0.f, 0.62f)));
}
