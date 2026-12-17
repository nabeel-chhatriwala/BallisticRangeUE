// SBRGameHud.h -- UI agent (wave 6): the in-game Slate overlay above the canvas HUD (Weapon/BRWeaponHUD): mode panel
// (UBRModeSubsystem::GetHudLines), big centre prompt, toasts, optional FPS counter. One SLeafWidget painted with
// FSlateDrawElement (no widget churn, ~0.05 ms); hit-test invisible. The flow subsystem fills it once per frame.
// W13 UI: campaign layer (UBRCampaignUi feeds Camp each frame): mission header + clock + objective tracker, big countdown,
// subtitles, judgment toasts, damage / suppression vignettes, hit-direction arc, AGENT DOWN / end banner, command hint.
// Text wrapping is cached in Tick (re-done only when the text changes); OnPaint only draws.
#pragma once

#include "CoreMinimal.h"
#include "Game/BRGameTypes.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SLeafWidget.h"

class SBRGameHud : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SBRGameHud) {}
	SLATE_END_ARGS()

	struct FToast
	{
		FString Text;
		float Age = 0.f;
		float Life = 3.f;
	};

	struct FLayout
	{
		float PanelTop = 118.f;       // mode panel: y of the top edge (1080p px)
		float PanelRight = 40.f;      // distance from the right edge
		float PanelWidth = 300.f;
		float PromptY = 0.24f;        // centre prompt: fraction of the height
		float ToastTop = 54.f;
		float FpsLeft = 40.f;
		float FpsTop = 20.f;
	};

	void Construct(const FArguments&) { SetVisibility(EVisibility::HitTestInvisible); }
	void SetLayout(const FLayout& L) { Layout = L; }

	// ── W13 UI campaign layer ──────────────────────────────────────────────────────────────────────────────────────
	struct FCampObjective
	{
		FString Text;
		uint8 State = 0;              // FBRObjective::EState: 0 active, 1 done, 2 failed
		int32 Count = 0;
		int32 Progress = 0;
		bool bOptional = false;
	};
	struct FCampaignHud
	{
		bool bActive = false;         // draw the campaign layer (a campaign mission runs and no menu is open)
		bool bModeLines = false;      // draw the mode runtime's HUD lines under the objectives (the "campaign" mode is the active mode)
		FString Title;
		float ClockS = 0.f;
		TArray<FCampObjective> Objectives;
		bool bTimer = false;
		FString TimerLabel;
		float TimerS = 0.f;
		bool bSub = false;            // subtitle (bottom centre)
		FString SubTag, SubName, SubText;
		FLinearColor SubColor = FLinearColor::White;
		float SubAlpha = 1.f;
		float Health01 = 1.f;
		float HitAge = 1.0e9f;        // s since the last hit on the player
		float HitYawDeg = 0.f;        // where it came from, relative to the view (0 ahead, +90 right)
		float Suppression01 = 0.f;
		bool bDown = false;
		float DownT = 0.f;
		bool bHint = false;
		FString HintKeys, HintText;
		float EndFade = 0.f;          // 0..1 banner between the mission end and the debrief / fail screen
		FString EndTitle, EndSub;
		bool bEndFail = false;
	};
	struct FJudgeToast
	{
		FString Head, Points, Sub;
		FLinearColor Color = FLinearColor::White;
		float Age = 0.f;
		float Life = 2.8f;
	};
	FCampaignHud Camp;
	TArray<FJudgeToast> Judgments;
	void AddJudgment(const FString& Head, const FString& Points, const FString& Sub, const FLinearColor& C);

	// state, set by the flow subsystem each frame
	FString ModeName;
	TArray<FBRHudLine> Lines;
	FString Prompt;
	TArray<FToast> Toasts;
	bool bShowFps = false;
	float FpsValue = 0.f, FrameMs = 0.f;
	double LastPaintMs = 0.0;   // measured cost of OnPaint (br.ui.Perf)

	void Tick(const FGeometry&, const double, const float Dt) override;
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                      int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(100.f, 100.f); }

private:
	int32 PaintCampaign(const FGeometry& G, FSlateWindowElementList& Out, int32 L, const FVector2f& Size) const;
	int32 PaintCampaignFx(const FGeometry& G, FSlateWindowElementList& Out, int32 L, const FVector2f& Size) const;
	void WrapCampaign();
	FLayout Layout;
	// cached wrapping (Tick)
	FString ObjKey, SubKey;
	TArray<TArray<FString>> ObjWrapped;
	TMap<FString, uint8> ObjSeen;        // objective text -> last state (a change or a new objective flashes its row)
	TMap<FString, float> ObjFlash;       // objective text -> seconds since it changed
	FString ObjMission;
	TArray<FString> SubLines;
	float SubPrefixW = 0.f;
	float CampFxAlpha = 0.f;
	float SubShownA = 0.f;
	float PromptAlpha = 0.f;
	float PanelAlpha = 0.f;
	FString PromptShown;
};
