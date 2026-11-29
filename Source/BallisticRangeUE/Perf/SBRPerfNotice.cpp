// Agent QA (wave 3): see SBRPerfNotice.h
#include "Perf/SBRPerfNotice.h"

#include "HAL/PlatformTime.h"
#include "Styling/CoreStyle.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace BRPerfNoticeImpl
{
constexpr float FadeInS = 0.15f;
constexpr float FadeOutS = 0.6f;

FSlateFontInfo Font(const TCHAR* Face, int32 Size, int32 Spacing)
{
	// Slate's default font is Roboto - the HUD's face (ABRWeaponHUD::TextR: Bold 140 for names, Regular 40-80 for sub labels)
	FSlateFontInfo F = FCoreStyle::GetDefaultFontStyle(FName(Face), Size);
	F.LetterSpacing = Spacing;
	return F;
}
}

void SBRPerfNotice::Construct(const FArguments& InArgs)
{
	SetVisibility(TAttribute<EVisibility>::CreateLambda([this]() { return Alpha() > 0.003f ? EVisibility::HitTestInvisible : EVisibility::Collapsed; }));
	ChildSlot
	.HAlign(HAlign_Left)
	.VAlign(VAlign_Top)
	.Padding(FMargin(40.f, 28.f, 0.f, 0.f))
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return TitleText; })
			.Font(BRPerfNoticeImpl::Font(TEXT("Bold"), 11, 140))
			.ColorAndOpacity_Lambda([this]() { return FSlateColor(FLinearColor(1.f, 1.f, 1.f, 0.88f * Alpha())); })
			.ShadowOffset(FVector2D(1.f, 1.f))
			.ShadowColorAndOpacity_Lambda([this]() { return FLinearColor(0.f, 0.f, 0.f, 0.55f * Alpha()); })
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		.Padding(FMargin(0.f, 3.f, 0.f, 0.f))
		[
			SNew(STextBlock)
			.Text_Lambda([this]() { return SubText; })
			.Visibility_Lambda([this]() { return SubText.IsEmpty() ? EVisibility::Collapsed : EVisibility::HitTestInvisible; })
			.Font(BRPerfNoticeImpl::Font(TEXT("Regular"), 9, 80))
			.ColorAndOpacity_Lambda([this]() { return FSlateColor(FLinearColor(0.78f, 0.80f, 0.80f, 0.75f * Alpha())); })
			.ShadowOffset(FVector2D(1.f, 1.f))
			.ShadowColorAndOpacity_Lambda([this]() { return FLinearColor(0.f, 0.f, 0.f, 0.5f * Alpha()); })
		]
	];
}

void SBRPerfNotice::Show(const FString& Title, const FString& Sub, float InHoldS)
{
	TitleText = FText::FromString(Title);
	SubText = FText::FromString(Sub);
	HoldS = FMath::Max(0.5f, InHoldS);
	// a new message while one is visible replaces it without blinking (no second fade-in)
	const double Now = FPlatformTime::Seconds();
	ShowT = Alpha() > 0.5f ? Now - BRPerfNoticeImpl::FadeInS : Now;
}

float SBRPerfNotice::Alpha() const
{
	const float T = static_cast<float>(FPlatformTime::Seconds() - ShowT);
	if (T < 0.f)
	{
		return 0.f;
	}
	const float In = FMath::Clamp(T / BRPerfNoticeImpl::FadeInS, 0.f, 1.f);
	const float Out = 1.f - FMath::Clamp((T - BRPerfNoticeImpl::FadeInS - HoldS) / BRPerfNoticeImpl::FadeOutS, 0.f, 1.f);
	return FMath::SmoothStep(0.f, 1.f, In) * Out;
}
