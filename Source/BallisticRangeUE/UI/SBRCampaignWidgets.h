// SBRCampaignWidgets.h -- W13 UI (2026-12-05): small Slate pieces of the MANDATE campaign screens: the ANN news-interlude
// panel (logo bug, LIVE tag, the anchor's current line, lower third with the headline, scrolling ticker) and the grade badge.
// Same look as SBRUITheme (dark translucent panels, one accent colour); the ANN red is the only extra colour.
#pragma once

#include "CoreMinimal.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SLeafWidget.h"

/** Scrolling news ticker text (clipped to its bounds); the scroll runs on real time, so it moves while the game is paused. */
class SBRNewsTicker : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SBRNewsTicker) : _Speed(80.f) {}
		SLATE_ARGUMENT(FString, Text)
		SLATE_ARGUMENT(float, Speed)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                      int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;
	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(200.f, 30.f); }

private:
	FString Text;
	float Speed = 80.f;
	mutable float TextW = -1.f;
};

namespace BRCampUI
{
/** ANN broadcast panel. Quote() is polled every frame (the anchor's current line; empty = nothing in the centre). */
TSharedRef<SWidget> NewsPanel(const FText& Headline, const FString& Ticker, TFunction<FText()> Quote, float Height, const FString& Slug = FString());
/** Square grade badge ("S" .. "D"; "" = a dash). */
TSharedRef<SWidget> GradeBadge(const FString& Grade, float Size);
/** Small coloured tag chip ("SECURED", "LOST", "RADIO"). */
TSharedRef<SWidget> Tag(const FString& Text, const FLinearColor& Color, bool bSolid = false);
}
