// Agent QA (wave 3): the quality governor's in-game notice - a small, game-styled text (the HUD's look: Roboto caps with
// letter spacing and a soft shadow, top-left, mirroring the HUD's time-of-day label top-right) that fades in, holds and fades
// out. Replaces the engine's grey debug message (no "'DisableAllScreenMessages' to suppress" hint). Hit-test invisible.
#pragma once

#include "CoreMinimal.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

class SBRPerfNotice : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SBRPerfNotice) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	/** Title e.g. "QUALITY  MEDIUM", Sub e.g. "AUTO  ·  DEBRIS 75 %" (empty: one line). HoldS: fully visible this long. */
	void Show(const FString& Title, const FString& Sub, float HoldS);

private:
	float Alpha() const;

	FText TitleText;
	FText SubText;
	double ShowT = -1e9;
	float HoldS = 3.f;
};
