#include "UI/SBRUITheme.h"

#include "Data/BRGameData.h"
#include "Rendering/DrawElements.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateBrush.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace BRUI
{
namespace
{
	FTheme GTheme;
	bool GLoaded = false;

	void Load()
	{
		GTheme = FTheme();
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("ui.json"));
		if (J.IsValid())
		{
			GTheme.Accent = BRData::Color(J, TEXT("accent"), GTheme.Accent);
			GTheme.Title = BRData::Str(J, TEXT("title"), GTheme.Title);
			GTheme.Subtitle = BRData::Str(J, TEXT("subtitle"), GTheme.Subtitle);
			GTheme.Version = BRData::Str(J, TEXT("version"), GTheme.Version);
			GTheme.RowH = static_cast<float>(BRData::Num(J, TEXT("rowHeight"), GTheme.RowH));
		}
		GLoaded = true;
	}
}

const FTheme& Get()
{
	if (!GLoaded)
	{
		Load();
	}
	return GTheme;
}

void Reload() { Load(); }

FSlateFontInfo Font(const TCHAR* Face, int32 Size, int32 Spacing)
{
	FSlateFontInfo F = FCoreStyle::GetDefaultFontStyle(FName(Face), Size);   // Roboto
	F.LetterSpacing = Spacing;
	return F;
}

const FSlateBrush* White() { return FCoreStyle::Get().GetBrush("WhiteBrush"); }
FLinearColor WithA(const FLinearColor& C, float A) { return FLinearColor(C.R, C.G, C.B, A); }
}

int32 SBRGradient::OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Cull, FSlateWindowElementList& Out, int32 LayerId,
                           const FWidgetStyle& Style, bool bParentEnabled) const
{
	const FVector2f Sz = G.GetLocalSize();
	TArray<FSlateGradientStop> Stops;
	Stops.Add(FSlateGradientStop(FVector2f(0.f, 0.f), From));
	Stops.Add(FSlateGradientStop(Sz, To));
	FSlateDrawElement::MakeGradient(Out, LayerId, G.ToPaintGeometry(), Stops, bVertical ? Orient_Vertical : Orient_Horizontal, ESlateDrawEffect::None);
	return LayerId;
}

// ─── SBRRow ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void SBRRow::Construct(const FArguments& InArgs)
{
	Kind = InArgs._Kind;
	Label = InArgs._Label;
	Value = InArgs._Value;
	Enabled = InArgs._Enabled;
	bPrimary = InArgs._Primary;
	bDanger = InArgs._Danger;
	OnClick = InArgs._OnClick;
	OnAdjust = InArgs._OnAdjust;
	OnFocused = InArgs._OnFocused;
	const BRUI::FTheme& T = BRUI::Get();
	const float H = InArgs._Compact ? 30.f : (bPrimary ? T.RowH + 8.f : T.RowH);
	const FSlateFontInfo LabelFont = BRUI::Font(bPrimary ? TEXT("Bold") : TEXT("Regular"), InArgs._FontPx, bPrimary ? 120 : 40);
	const FSlateFontInfo ValueFont = BRUI::Font(TEXT("Bold"), FMath::Max(10, InArgs._FontPx - 1), 20);
	const bool bHasValue = Value.IsSet();
	const bool bArrows = Kind == EKind::Selector;

	auto Arrow = [this](const TCHAR* Glyph, const FSlateFontInfo& F) -> TSharedRef<SWidget>
	{
		return SNew(STextBlock)
			.Text(FText::FromString(Glyph))
			.Font(F)
			.ColorAndOpacity_Lambda([this]()
			{
				const BRUI::FTheme& Th = BRUI::Get();
				return FSlateColor(BRUI::WithA(FMath::Lerp(Th.Dim, Th.Accent, Glow), IsRowEnabled() ? FMath::Lerp(0.35f, 1.f, Glow) : 0.15f));
			});
	};

	ChildSlot
	[
		SNew(SBox)
		.HeightOverride(H)
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			[
				SNew(SImage)
				.Image(BRUI::White())
				.ColorAndOpacity_Lambda([this]()
				{
					const BRUI::FTheme& Th = BRUI::Get();
					FLinearColor C = bPrimary ? BRUI::WithA(Th.Accent, 0.10f + 0.20f * Glow) : FLinearColor(1.f, 1.f, 1.f, 0.045f * Glow + 0.015f);
					if (Glow > 0.01f && !bPrimary) { C = FMath::Lerp(C, BRUI::WithA(bDanger ? Th.Danger : Th.Accent, 0.16f), Glow * 0.6f); }
					C.A = FMath::Min(1.f, C.A + 0.07f * Press);
					return FSlateColor(C);
				})
			]
			+ SOverlay::Slot().HAlign(HAlign_Left)
			[
				SNew(SBox)
				.WidthOverride_Lambda([this]() { return 3.f * Glow + (bPrimary ? 2.f : 0.f); })
				[
					SNew(SImage)
					.Image(BRUI::White())
					.ColorAndOpacity_Lambda([this]() { return FSlateColor(bDanger ? BRUI::Get().Danger : BRUI::Get().Accent); })
				]
			]
			+ SOverlay::Slot().Padding(FMargin(16.f + 0.f, 0.f, 12.f, 0.f)).VAlign(VAlign_Center)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text_Lambda([this]() { const FText L = Label.Get(FText::GetEmpty()); return bPrimary ? FText::FromString(L.ToString().ToUpper()) : L; })
					.Font(LabelFont)
					.ColorAndOpacity_Lambda([this]()
					{
						const BRUI::FTheme& Th = BRUI::Get();
						if (!IsRowEnabled()) { return FSlateColor(BRUI::WithA(Th.Dim, 0.4f)); }
						FLinearColor Base = bPrimary ? Th.Text : Th.Dim;
						FLinearColor Hi = bDanger ? Th.Danger : Th.Text;
						return FSlateColor(FMath::Lerp(Base, Hi, Glow));
					})
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SNew(SBox)
					.Visibility(bHasValue ? EVisibility::Visible : EVisibility::Collapsed)
					.MinDesiredWidth(bArrows ? 250.f : 0.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)
						[
							SNew(SBox).Visibility(bArrows ? EVisibility::Visible : EVisibility::Collapsed)[ Arrow(TEXT("‹"), BRUI::Font(TEXT("Bold"), InArgs._FontPx + 6)) ]
						]
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Justification(bArrows ? ETextJustify::Center : ETextJustify::Right)
							.Text_Lambda([this]() { return Value.Get(FText::GetEmpty()); })
							.Font(ValueFont)
							.ColorAndOpacity_Lambda([this]()
							{
								const BRUI::FTheme& Th = BRUI::Get();
								if (!IsRowEnabled()) { return FSlateColor(BRUI::WithA(Th.Dim, 0.4f)); }
								return FSlateColor(Kind == EKind::Selector ? FMath::Lerp(Th.Text, Th.Accent, Glow * 0.8f) : FMath::Lerp(Th.Dim, Th.Text, Glow));
							})
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.f, 0.f, 0.f, 0.f)
						[
							SNew(SBox).Visibility(bArrows ? EVisibility::Visible : EVisibility::Collapsed)[ Arrow(TEXT("›"), BRUI::Font(TEXT("Bold"), InArgs._FontPx + 6)) ]
						]
					]
				]
			]
		]
	];
}

void SBRRow::Tick(const FGeometry& G, const double Now, const float Dt)
{
	const float Target = (bFocused && IsRowEnabled()) ? 1.f : (bSelected ? 0.42f : 0.f);
	Glow += (Target - Glow) * FMath::Min(1.f, Dt * 16.f);
	if (FMath::Abs(Target - Glow) < 0.004f) { Glow = Target; }
	Press += ((bDown ? 1.f : 0.f) - Press) * FMath::Min(1.f, Dt * 22.f);
}

void SBRRow::Activate()
{
	const TSharedRef<SBRRow> Keep = SharedThis(this);   // the action may rebuild the whole screen (this row included)
	if (!IsRowEnabled()) { return; }
	if (Kind == EKind::Selector) { Adjust(1); return; }
	OnClick.ExecuteIfBound();
}

void SBRRow::Adjust(int32 Dir)
{
	const TSharedRef<SBRRow> Keep = SharedThis(this);
	if (Kind == EKind::Selector && IsRowEnabled()) { OnAdjust.ExecuteIfBound(Dir); }
}

FString SBRRow::DebugText() const
{
	FString S = Label.Get(FText::GetEmpty()).ToString();
	if (Value.IsSet()) { S += TEXT(" = ") + Value.Get(FText::GetEmpty()).ToString(); }
	return S;
}

FReply SBRRow::OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E)
{
	if (E.GetEffectingButton() != EKeys::LeftMouseButton) { return FReply::Unhandled(); }
	bDown = true;
	OnFocused.ExecuteIfBound();
	return FReply::Handled().CaptureMouse(AsShared());
}

FReply SBRRow::OnMouseButtonUp(const FGeometry& G, const FPointerEvent& E)
{
	if (E.GetEffectingButton() != EKeys::LeftMouseButton || !bDown) { return FReply::Unhandled(); }
	bDown = false;
	const TSharedRef<SBRRow> Keep = SharedThis(this);
	const FReply R = FReply::Handled().ReleaseMouseCapture();
	if (!G.IsUnderLocation(E.GetScreenSpacePosition())) { return R; }
	if (!IsRowEnabled()) { return R; }
	if (Kind == EKind::Selector)
	{
		const float X = G.AbsoluteToLocal(E.GetScreenSpacePosition()).X;
		const float W = G.GetLocalSize().X;
		Adjust(X >= W - 130.f ? 1 : (X >= W - 270.f ? -1 : 1));
	}
	else
	{
		OnClick.ExecuteIfBound();
	}
	return R;
}

void SBRRow::OnMouseEnter(const FGeometry& G, const FPointerEvent& E)
{
	SCompoundWidget::OnMouseEnter(G, E);
	OnFocused.ExecuteIfBound();
}
