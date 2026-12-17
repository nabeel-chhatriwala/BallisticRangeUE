// SBRMenu.h -- UI agent (wave 6): the full-screen menu (Main / Modes / Loadout / Humans / Settings / Controls / Pause / Results).
// One widget, one screen at a time. Keyboard navigation is done here (the flow subsystem's input pre-processor forwards
// keys to HandleKey), the mouse goes through SBRRow. Plain Slate.
#pragma once

#include "CoreMinimal.h"
#include "Campaign/BRCampaignTypes.h"
#include "Game/BRGameTypes.h"
#include "UI/BRGameFlowSubsystem.h"
#include "UI/SBRUITheme.h"
#include "Widgets/SCompoundWidget.h"

class SBorder;
class SBox;
class SScrollBox;
class UBRCampaignUi;

class SBRMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SBRMenu) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, UBRGameFlowSubsystem* InOwner);
	/** Builds and shows a screen. bAnimate: fade / slide in. */
	void ShowScreen(EBRScreen S, bool bAnimate = true);
	/** Keyboard / gamepad navigation; true = consumed. */
	bool HandleKey(const FKey& Key);
	/** Text dump of the current screen (rows, focus) for br.ui.Dump. */
	FString Dump() const;
	/** Test hook: click the row at index (br.ui.Click). */
	bool ClickRow(int32 Index);
	/** W13 UI test hook (br.ui.ClickText): the first row whose label / value contains Sub (case-insensitive), or null. */
	TSharedPtr<SBRRow> FindRow(const FString& Sub) const;
	EBRScreen GetShownScreen() const { return Screen; }
	virtual void Tick(const FGeometry& G, const double Now, const float Dt) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }

private:
	struct FNavItem
	{
		TSharedPtr<SBRRow> Row;
		int32 Col = 0;
		int32 Tag = -1;                    // mode index / slot index / option index
		TWeakPtr<SScrollBox> Scroll;       // list to keep the row in view
	};

	// framework
	TSharedRef<SBRRow> NewRow(int32 Col, SBRRow::EKind Kind, TAttribute<FText> Label, TAttribute<FText> Value, TFunction<void()> OnClick, TFunction<void(int32)> OnAdjust,
	                          bool bPrimary = false, bool bDanger = false, TAttribute<bool> Enabled = true, int32 NavTag = -1, TSharedPtr<SScrollBox> Scroll = nullptr,
	                          bool bCompact = false, int32 FontPx = 15);
	TSharedRef<SBRRow> Button(int32 Col, const FText& Label, TFunction<void()> OnClick, bool bPrimary = false, bool bDanger = false, TAttribute<bool> Enabled = true, int32 NavTag = -1,
	                          TSharedPtr<SScrollBox> Scroll = nullptr, bool bCompact = false);
	TSharedRef<SBRRow> Selector(int32 Col, TAttribute<FText> Label, TAttribute<FText> Value, TFunction<void(int32)> OnAdjust, TAttribute<bool> Enabled = true, int32 NavTag = -1,
	                            TSharedPtr<SScrollBox> Scroll = nullptr);
	TSharedRef<SWidget> Panel(TSharedRef<SWidget> Child, float PadX = 20.f, float PadY = 16.f, bool bAccent = true) const;
	TSharedRef<SWidget> Caption(const FText& T, bool bAccent = false) const;
	TSharedRef<SWidget> Frame(const FText& Crumb, TSharedRef<SWidget> Body, const FText& Hints) const;
	TSharedRef<SWidget> Wrapped(TAttribute<FText> T, int32 Px, const FLinearColor& C, float WrapAt = 0.f) const;
	TSharedRef<SWidget> KV(const FText& K, const FText& V, const FLinearColor& VC) const;
	void SetFocus(int32 Index, bool bFromPointer = false);
	void Step(int32 Dir);
	void Column(int32 Dir);
	int32 ColCount() const;
	void ClearNav();
	void SetContent(TSharedRef<SWidget> Body, TSharedRef<SWidget> Backdrop);
	int32 CountCol(int32 Col) const;
	void RefreshDetail(bool bKeepFocus);

	// screens
	void BuildMain();
	void BuildModes();
	void BuildModesDetail();
	void BuildLoadout();
	void BuildLoadoutDetail();
	void BuildHumans();
	void BuildSettings();
	void BuildControls();
	void BuildPause();
	void BuildResults();

	// ── W13 UI: campaign screens (UI/SBRCampaignScreens.cpp) ─────────────────────────────────────────────────────────
	void BuildCampaign();
	void BuildCampaignDetail();
	void BuildPrologue();
	void BuildBriefing();
	void BuildDebrief();
	void BuildMissionFailed();
	void BuildCodex();
	void BuildCodexDetail();
	void BuildEnding();
	void BuildCredits();
	void BuildCampaignPause();
	void BuildConfirm();
	/** Campaign-screen keys (confirm dialog, Enter = skip a voiced line, Esc routes); true = consumed. */
	bool HandleCampaignKey(const FKey& Key);
	/** Modal confirmation over the current screen (Esc / Cancel closes it). */
	void Confirm(const FText& Title, const FText& Body, const FText& OkLabel, TFunction<void()> OnOk, bool bDanger = true);
	/** Plays a screen's voiced lines once per Key (a rebuild of the same screen does not restart them). */
	void StartScreenLines(const FString& Key, const TArray<FName>& Lines);
	void StopScreenLines();
	/** Current voiced line strip (speaker in the character colour + text + progress), polled every frame. */
	TSharedRef<SWidget> Transcript(bool bLarge = false, bool bNoNews = false);
	UBRCampaignUi* Camp() const;
	/** W13 UI overflow fix: wraps a scroll box with a visible scroll cue (top / bottom fade, "MORE" tag, thin bar). bTarget = PgUp /
	 *  PgDn (and the right stick) scroll it; targets are tried in the order they were added. */
	TSharedRef<SWidget> Scrolled(TSharedRef<SScrollBox> S, bool bTarget = true);
	/** PgUp / PgDn: scrolls the first target that can still move that way. false = no target on this screen. */
	bool ScrollTargetsBy(int32 Dir);
	TArray<TWeakPtr<SScrollBox>> ScrollTargets;
	void OpenBriefing(FName MissionId, bool bPush = true);
	void OpenCampaignRoot();
	TArray<FBRCampaignChapterInfo> CampChapters;
	TArray<FBRCodexEntry> CodexList;
	int32 SelChapter = 0;
	int32 SelCodex = 0;
	int32 WantFocus = INDEX_NONE;     // a builder may name the row that takes the first focus
	enum class ECampView : uint8 { Normal, Prologue, Credits };
	ECampView CampView = ECampView::Normal;
	struct FConfirmState
	{
		bool bOpen = false;
		FText Title, Body, Ok;
		TFunction<void()> OnOk;
		bool bDanger = true;
		EBRScreen On = EBRScreen::None;
	};
	FConfirmState Conf;
	FString LinesKey;

	// data (real subsystems; demo data when -BRMenuTest and the real list is empty)
	const TArray<FBRModeInfo>& Modes() const;
	const TArray<FBRGunInfo>& Guns() const;
	const TArray<FBRModeOption>& HumanOpts() const;
	const FBRGunInfo* GunById(FName Id) const;
	FText ModeName(FName Id) const;
	FString OptLabel(const FBRModeOption& O, int32 Idx) const;
	FText PersistedLabel(const TCHAR* Key) const;

	TWeakObjectPtr<UBRGameFlowSubsystem> Owner;
	EBRScreen Screen = EBRScreen::None;
	TSharedPtr<SBorder> Content;
	TSharedPtr<SBorder> BackdropHolder;
	TSharedPtr<SBox> Detail;
	TSharedPtr<SScrollBox> ListScroll;
	TArray<FNavItem> Nav;
	int32 Focus = -1;
	int32 Col0Count = 0;
	float Fade = 1.f;
	bool bBuilding = false;

	// per-screen state
	int32 SelMode = 0;
	TMap<FName, TMap<FName, int32>> ModeOpt;
	FBRLoadout Work;
	bool bWorkInit = false;
	int32 Slot = 0;
	TMap<FName, int32> HumanOpt;
	FBRSettings WorkSettings;
	FIntPoint DispRes = FIntPoint(1920, 1080);
	int32 DispMode = 1;
	bool bDispVSync = false;
	bool bDispPending = false;
	TArray<FIntPoint> ResList;
	TSharedPtr<class STextBlock> HelpText;
	FString HelpStr;
};
