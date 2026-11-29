// SBRUITheme.h -- UI agent (wave 6): look + small reusable Slate widgets for the game menu / HUD.
// Dark translucent panels, thin accent lines, ONE accent colour (Config/BRData/ui.json "accent"), Roboto (engine default
// font, Apache 2.0). Everything is authored in 1080p pixels; Slate's DPI scale handles 1440p / 4K.
#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SLeafWidget.h"

struct FSlateBrush;

namespace BRUI
{
struct FTheme
{
	FLinearColor Accent = FLinearColor::FromSRGBColor(FColor(232, 163, 61));
	FLinearColor Panel = FLinearColor(0.004f, 0.0055f, 0.007f, 0.80f);   // dark translucent panel
	FLinearColor PanelHi = FLinearColor(0.012f, 0.016f, 0.022f, 0.92f);
	FLinearColor Line = FLinearColor(1.f, 1.f, 1.f, 0.10f);
	FLinearColor Text = FLinearColor::FromSRGBColor(FColor(236, 238, 242));
	FLinearColor Dim = FLinearColor::FromSRGBColor(FColor(150, 158, 170));
	FLinearColor Danger = FLinearColor::FromSRGBColor(FColor(226, 84, 72));
	FLinearColor Good = FLinearColor::FromSRGBColor(FColor(118, 204, 134));
	FString Title = TEXT("BALLISTIC RANGE");
	FString Subtitle = TEXT("PRECISION SHOOTING SIMULATOR");
	FString Version = TEXT("v0.6");
	float RowH = 38.f;
};

/** Loaded from Config/BRData/ui.json on first use; Reload() re-reads. */
const FTheme& Get();
void Reload();
FSlateFontInfo Font(const TCHAR* Face, int32 Size, int32 Spacing = 0);
const FSlateBrush* White();
FLinearColor WithA(const FLinearColor& C, float A);
}

/** Horizontal / vertical two-colour gradient (alpha ramps for the fly-by scrim). */
class SBRGradient : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SBRGradient) : _From(FLinearColor::Black), _To(FLinearColor::Transparent), _Vertical(false) {}
		SLATE_ARGUMENT(FLinearColor, From)
		SLATE_ARGUMENT(FLinearColor, To)
		SLATE_ARGUMENT(bool, Vertical)
	SLATE_END_ARGS()
	void Construct(const FArguments& InArgs) { From = InArgs._From; To = InArgs._To; bVertical = InArgs._Vertical; }
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                      int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(10.f, 10.f); }
private:
	FLinearColor From, To;
	bool bVertical = false;
};

/** One menu row: a button (click) or a selector (left / right arrows). The menu owns keyboard focus; the row animates a glow. */
class SBRRow : public SCompoundWidget
{
public:
	enum class EKind : uint8 { Button, Selector };
	DECLARE_DELEGATE_OneParam(FOnAdjust, int32);

	SLATE_BEGIN_ARGS(SBRRow) : _Kind(EKind::Button), _Primary(false), _Danger(false), _Enabled(true), _FontPx(15), _Compact(false) {}
		SLATE_ARGUMENT(EKind, Kind)
		SLATE_ATTRIBUTE(FText, Label)
		SLATE_ATTRIBUTE(FText, Value)
		SLATE_ARGUMENT(bool, Primary)
		SLATE_ARGUMENT(bool, Danger)
		SLATE_ATTRIBUTE(bool, Enabled)
		SLATE_ARGUMENT(int32, FontPx)
		SLATE_ARGUMENT(bool, Compact)
		SLATE_EVENT(FSimpleDelegate, OnClick)
		SLATE_EVENT(FOnAdjust, OnAdjust)
		SLATE_EVENT(FSimpleDelegate, OnFocused)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void SetFocused(bool bIn) { bFocused = bIn; }
	void SetSelected(bool bIn) { bSelected = bIn; }   // permanent faint highlight (the chosen mode / slot)
	bool IsFocusedRow() const { return bFocused; }
	bool IsSelector() const { return Kind == EKind::Selector; }
	bool IsRowEnabled() const { return Enabled.Get(true); }
	void Activate();                 // Enter / click
	void Adjust(int32 Dir);          // left / right (selector)
	FString DebugText() const;       // label + value, for br.ui.Dump
	virtual void Tick(const FGeometry& G, const double Now, const float Dt) override;
	virtual FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override;
	virtual FReply OnMouseButtonUp(const FGeometry& G, const FPointerEvent& E) override;
	virtual void OnMouseEnter(const FGeometry& G, const FPointerEvent& E) override;
	virtual bool SupportsKeyboardFocus() const override { return false; }
	virtual FCursorReply OnCursorQuery(const FGeometry&, const FPointerEvent&) const override { return FCursorReply::Cursor(EMouseCursor::Default); }

private:
	EKind Kind = EKind::Button;
	TAttribute<FText> Label, Value;
	TAttribute<bool> Enabled;
	bool bPrimary = false, bDanger = false;
	bool bFocused = false;
	bool bSelected = false;
	bool bDown = false;
	float Glow = 0.f, Press = 0.f;
	FSimpleDelegate OnClick;
	FOnAdjust OnAdjust;
	FSimpleDelegate OnFocused;
};
