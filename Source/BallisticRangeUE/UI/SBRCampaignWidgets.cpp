// SBRCampaignWidgets.cpp -- W13 UI (2026-12-05). See SBRCampaignWidgets.h.
#include "UI/SBRCampaignWidgets.h"

#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Rendering/DrawElements.h"
#include "UI/SBRUITheme.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace BRCampWid
{
const FLinearColor AnnRed = FLinearColor::FromSRGBColor(FColor(196, 28, 36));
const FLinearColor AnnNavy = FLinearColor(0.006f, 0.012f, 0.032f, 0.94f);

TSharedRef<SWidget> Txt(const FText& Tx, int32 Px, const FLinearColor& C, const TCHAR* Face = TEXT("Regular"), int32 Sp = 0)
{
	return SNew(STextBlock).Text(Tx).Font(BRUI::Font(Face, Px, Sp)).ColorAndOpacity(C);
}
TSharedRef<SWidget> Fill(const FLinearColor& C)
{
	return SNew(SImage).Image(BRUI::White()).ColorAndOpacity(C);
}
}

// ─── ticker ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRNewsTicker::Construct(const FArguments& InArgs)
{
	Text = InArgs._Text;
	Speed = InArgs._Speed;
	SetClipping(EWidgetClipping::ClipToBounds);
	SetVisibility(EVisibility::HitTestInvisible);
}

int32 SBRNewsTicker::OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Cull, FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& Style,
                             bool bParentEnabled) const
{
	if (Text.IsEmpty()) { return LayerId; }
	const FSlateFontInfo F = BRUI::Font(TEXT("Bold"), 13, 60);
	if (TextW < 0.f && FSlateApplication::IsInitialized())
	{
		TextW = FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Text, F).X;
	}
	const float Gap = 80.f;
	const float Period = FMath::Max(1.f, TextW + Gap);
	const float Off = FMath::Fmod(static_cast<float>(FPlatformTime::Seconds()) * Speed, Period);
	const FVector2f Sz = G.GetLocalSize();
	const float Y = (Sz.Y - 18.f) * 0.5f;
	for (float X = -Off; X < Sz.X; X += Period)
	{
		FSlateDrawElement::MakeText(Out, LayerId, G.ToPaintGeometry(FVector2f(TextW + 10.f, 24.f), FSlateLayoutTransform(FVector2f(X, Y))), Text, F, ESlateDrawEffect::None,
		                            FLinearColor(0.93f, 0.94f, 0.96f, 1.f));
	}
	return LayerId + 1;
}

// ─── panels ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRCampUI
{
TSharedRef<SWidget> Tag(const FString& Text, const FLinearColor& Color, bool bSolid)
{
	return SNew(SBorder)
		.BorderImage(BRUI::White())
		.BorderBackgroundColor(bSolid ? Color : BRUI::WithA(Color, 0.16f))
		.Padding(FMargin(8.f, 2.f))
		[
			SNew(STextBlock).Text(FText::FromString(Text.ToUpper())).Font(BRUI::Font(TEXT("Bold"), 10, 160))
			.ColorAndOpacity(bSolid ? FLinearColor(0.02f, 0.02f, 0.02f, 1.f) : Color)
		];
}

TSharedRef<SWidget> GradeBadge(const FString& Grade, float Size)
{
	const BRUI::FTheme& Th = BRUI::Get();
	FLinearColor C = Th.Dim;
	if (Grade == TEXT("S")) { C = Th.Accent; }
	else if (Grade == TEXT("A")) { C = Th.Good; }
	else if (Grade == TEXT("B")) { C = FLinearColor::FromSRGBColor(FColor(127, 184, 255)); }
	else if (Grade == TEXT("C")) { C = FLinearColor::FromSRGBColor(FColor(214, 196, 120)); }
	else if (Grade == TEXT("D")) { C = Th.Danger; }
	return SNew(SBox).WidthOverride(Size).HeightOverride(Size)
		[
			SNew(SOverlay)
			+ SOverlay::Slot()[BRCampWid::Fill(BRUI::WithA(C, 0.13f))]
			+ SOverlay::Slot().VAlign(VAlign_Top)[SNew(SBox).HeightOverride(3.f)[BRCampWid::Fill(C)]]
			+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
			[
				SNew(STextBlock).Text(FText::FromString(Grade.IsEmpty() ? TEXT("-") : Grade)).Font(BRUI::Font(TEXT("Bold"), FMath::RoundToInt(Size * 0.5f), 0)).ColorAndOpacity(C)
			]
		];
}

TSharedRef<SWidget> NewsPanel(const FText& Headline, const FString& Ticker, TFunction<FText()> Quote, float Height, const FString& Slug)
{
	using namespace BRCampWid;
	const FString SlugS = Slug.IsEmpty() ? FString(TEXT("HALDEN")) : Slug;
	const FString TickS = Ticker.IsEmpty() ? FString(TEXT("ARLAND NATIONAL NEWS")) : Ticker;
	return SNew(SBox).HeightOverride(Height)
		[
			SNew(SOverlay)
			+ SOverlay::Slot()[Fill(AnnNavy)]
			+ SOverlay::Slot()[SNew(SBRGradient).From(FLinearColor(0.05f, 0.09f, 0.22f, 0.55f)).To(FLinearColor(0.f, 0.f, 0.f, 0.f)).Vertical(true)]
			+ SOverlay::Slot().VAlign(VAlign_Top)[SNew(SBox).HeightOverride(2.f)[Fill(AnnRed)]]
			// logo bug + LIVE
			+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(22.f, 20.f, 0.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(AnnRed).Padding(FMargin(10.f, 3.f))[Txt(FText::FromString(TEXT("ANN")), 18, FLinearColor::White, TEXT("Bold"), 200)]
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12.f, 0.f, 0.f, 0.f)
				[
					Txt(FText::FromString(TEXT("ARLAND NATIONAL NEWS")), 10, FLinearColor(0.8f, 0.83f, 0.9f, 1.f), TEXT("Bold"), 260)
				]
			]
			+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(FMargin(0.f, 22.f, 22.f, 0.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 10.f, 0.f)
				[
					Txt(FText::FromString(SlugS.ToUpper()), 10, FLinearColor(0.8f, 0.83f, 0.9f, 1.f), TEXT("Bold"), 220)
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(AnnRed).Padding(FMargin(8.f, 2.f))[Txt(FText::FromString(TEXT("LIVE")), 10, FLinearColor::White, TEXT("Bold"), 200)]
				]
			]
			// the anchor's current line (stands in for the broadcast still)
			+ SOverlay::Slot().VAlign(VAlign_Center).HAlign(HAlign_Center).Padding(FMargin(60.f, 40.f, 60.f, 96.f))
			[
				SNew(STextBlock)
				.Text_Lambda([Quote]() { return Quote ? Quote() : FText::GetEmpty(); })
				.Font(BRUI::Font(TEXT("Italic"), 19, 0))
				.ColorAndOpacity(FLinearColor(0.92f, 0.93f, 0.96f, 1.f))
				.Justification(ETextJustify::Center)
				.AutoWrapText(true)
				.LineHeightPercentage(1.2f)
			]
			// lower third + ticker
			+ SOverlay::Slot().VAlign(VAlign_Bottom)
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(22.f, 0.f, 22.f, 8.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth()
					[
						SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(AnnRed).Padding(FMargin(10.f, 8.f)).VAlign(VAlign_Center)
						[
							Txt(FText::FromString(TEXT("BREAKING")), 11, FLinearColor::White, TEXT("Bold"), 200)
						]
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(FLinearColor(0.93f, 0.94f, 0.95f, 0.97f)).Padding(FMargin(14.f, 6.f)).VAlign(VAlign_Center)
						[
							SNew(STextBlock).Text(FText::FromString(Headline.ToString().ToUpper())).Font(BRUI::Font(TEXT("Bold"), 17, 40))
							.ColorAndOpacity(FLinearColor(0.02f, 0.025f, 0.04f, 1.f)).AutoWrapText(true)
						]
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SBox).HeightOverride(30.f)
					[
						SNew(SOverlay)
						+ SOverlay::Slot()[Fill(FLinearColor(0.f, 0.f, 0.f, 0.72f))]
						+ SOverlay::Slot()
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SBorder).BorderImage(BRUI::White()).BorderBackgroundColor(AnnRed).Padding(FMargin(10.f, 0.f)).VAlign(VAlign_Center)
								[
									Txt(FText::FromString(TEXT("ANN")), 11, FLinearColor::White, TEXT("Bold"), 160)
								]
							]
							+ SHorizontalBox::Slot().FillWidth(1.f).Padding(10.f, 0.f, 0.f, 0.f)[SNew(SBRNewsTicker).Text(TickS.ToUpper()).Speed(70.f)]
						]
					]
				]
			]
		];
}
}
