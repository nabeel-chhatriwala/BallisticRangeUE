// SBRGameHud.h -- UI agent (wave 6): the in-game Slate overlay above the canvas HUD (Weapon/BRWeaponHUD): mode panel
// (UBRModeSubsystem::GetHudLines), big centre prompt, toasts, optional FPS counter. One SLeafWidget painted with
// FSlateDrawElement (no widget churn, ~0.05 ms); hit-test invisible. The flow subsystem fills it once per frame.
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
	FLayout Layout;
	float PromptAlpha = 0.f;
	float PanelAlpha = 0.f;
	FString PromptShown;
};
