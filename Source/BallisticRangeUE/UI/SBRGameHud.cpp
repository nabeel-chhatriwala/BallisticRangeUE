#include "UI/SBRGameHud.h"

#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Rendering/DrawElements.h"
#include "UI/SBRUITheme.h"

namespace
{
	float MeasureW(const FString& S, const FSlateFontInfo& F)
	{
		if (!FSlateApplication::IsInitialized()) { return S.Len() * 8.f; }
		const TSharedRef<FSlateFontMeasure> M = FSlateApplication::Get().GetRenderer()->GetFontMeasureService();
		return M->Measure(S, F).X;
	}
	void Box(FSlateWindowElementList& L, int32 Layer, const FGeometry& G, float X, float Y, float W, float H, const FLinearColor& C)
	{
		FSlateDrawElement::MakeBox(L, Layer, G.ToPaintGeometry(FVector2f(W, H), FSlateLayoutTransform(FVector2f(X, Y))), BRUI::White(), ESlateDrawEffect::None, C);
	}
	void Txt(FSlateWindowElementList& L, int32 Layer, const FGeometry& G, const FString& S, const FSlateFontInfo& F, float X, float Y, const FLinearColor& C, float Shadow = 0.6f)
	{
		if (Shadow > 0.f)
		{
			FSlateDrawElement::MakeText(L, Layer, G.ToPaintGeometry(FVector2f(400.f, 80.f), FSlateLayoutTransform(FVector2f(X + 1.f, Y + 1.5f))), S, F, ESlateDrawEffect::None, FLinearColor(0.f, 0.f, 0.f, C.A * Shadow));
		}
		FSlateDrawElement::MakeText(L, Layer + 1, G.ToPaintGeometry(FVector2f(400.f, 80.f), FSlateLayoutTransform(FVector2f(X, Y))), S, F, ESlateDrawEffect::None, C);
	}
}

void SBRGameHud::Tick(const FGeometry&, const double, const float Dt)
{
	for (int32 I = Toasts.Num() - 1; I >= 0; --I)
	{
		Toasts[I].Age += Dt;
		if (Toasts[I].Age > Toasts[I].Life) { Toasts.RemoveAt(I); }
	}
	if (!Prompt.IsEmpty()) { PromptShown = Prompt; }
	PromptAlpha += ((Prompt.IsEmpty() ? 0.f : 1.f) - PromptAlpha) * FMath::Min(1.f, Dt * 9.f);
	PanelAlpha += ((Lines.Num() > 0 ? 1.f : 0.f) - PanelAlpha) * FMath::Min(1.f, Dt * 7.f);
}

int32 SBRGameHud::OnPaint(const FPaintArgs& Args, const FGeometry& G, const FSlateRect& Cull, FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle& Style,
                          bool bParentEnabled) const
{
	const double T0 = FPlatformTime::Seconds();
	const BRUI::FTheme& Th = BRUI::Get();
	const FVector2f Size = G.GetLocalSize();
	int32 L = LayerId;

	// ── mode panel (top right, under the time-of-day label) ─────────────────────────────────────────────────────────
	if (PanelAlpha > 0.01f && Lines.Num() > 0)
	{
		const float W = Layout.PanelWidth;
		const float X = Size.X - Layout.PanelRight - W;
		float Y = Layout.PanelTop;
		const FSlateFontInfo FLabel = BRUI::Font(TEXT("Regular"), 13, 60);
		const FSlateFontInfo FValue = BRUI::Font(TEXT("Bold"), 15, 20);
		const FSlateFontInfo FBig = BRUI::Font(TEXT("Bold"), 34, 0);
		const FSlateFontInfo FHead = BRUI::Font(TEXT("Bold"), 11, 200);
		float H = 14.f + (ModeName.IsEmpty() ? 0.f : 22.f);
		for (const FBRHudLine& Ln : Lines) { H += Ln.bBig ? 52.f : 25.f; }
		const float A = PanelAlpha;
		Box(Out, L, G, X, Y, W, H, FLinearColor(0.004f, 0.006f, 0.008f, 0.62f * A));
		Box(Out, L + 1, G, X, Y, W, 2.f, BRUI::WithA(Th.Accent, 0.9f * A));
		float Cy = Y + 9.f;
		if (!ModeName.IsEmpty())
		{
			Txt(Out, L + 2, G, ModeName.ToUpper(), FHead, X + 14.f, Cy + 3.f, BRUI::WithA(Th.Accent, A), 0.f);
			Cy += 22.f;
		}
		for (const FBRHudLine& Ln : Lines)
		{
			const FString Lab = Ln.Label.ToString();
			const FString Val = Ln.Value.ToString();
			FLinearColor C = Ln.Color; C.A *= A;
			if (Ln.bBig)
			{
				if (!Lab.IsEmpty()) { Txt(Out, L + 2, G, Lab.ToUpper(), FLabel, X + 14.f, Cy + 2.f, BRUI::WithA(Th.Dim, A), 0.f); }
				const float Wv = MeasureW(Val, FBig);
				Txt(Out, L + 2, G, Val, FBig, X + W - 14.f - Wv, Cy + 8.f, C);
				Cy += 52.f;
			}
			else
			{
				Txt(Out, L + 2, G, Lab.ToUpper(), FLabel, X + 14.f, Cy + 3.f, BRUI::WithA(Th.Dim, A), 0.f);
				const float Wv = MeasureW(Val, FValue);
				Txt(Out, L + 2, G, Val, FValue, X + W - 14.f - Wv, Cy + 2.f, C);
				Cy += 25.f;
			}
		}
		L += 5;
	}

	// ── centre prompt ───────────────────────────────────────────────────────────────────────────────────────────────
	if (PromptAlpha > 0.01f && !PromptShown.IsEmpty())
	{
		const FSlateFontInfo F = BRUI::Font(TEXT("Bold"), 58, 160);
		const FString S = PromptShown.ToUpper();
		const float W = MeasureW(S, F);
		const float Y = Size.Y * Layout.PromptY;
		const float Pulse = 0.9f + 0.1f * FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 5.f);
		Box(Out, L, G, Size.X * 0.5f - W * 0.5f - 12.f, Y + 74.f, W + 24.f, 2.f, BRUI::WithA(Th.Accent, 0.8f * PromptAlpha));
		Txt(Out, L + 1, G, S, F, Size.X * 0.5f - W * 0.5f, Y, FLinearColor(1.f, 1.f, 1.f, PromptAlpha * Pulse), 0.7f);
		L += 4;
	}

	// ── toasts ──────────────────────────────────────────────────────────────────────────────────────────────────────
	{
		const FSlateFontInfo F = BRUI::Font(TEXT("Regular"), 16, 40);
		float Y = Layout.ToastTop;
		for (const FToast& T : Toasts)
		{
			const float In = FMath::Clamp(T.Age / 0.2f, 0.f, 1.f);
			const float OutA = FMath::Clamp((T.Life - T.Age) / 0.4f, 0.f, 1.f);
			const float A = In * OutA;
			const float W = MeasureW(T.Text, F) + 44.f;
			const float X = Size.X * 0.5f - W * 0.5f;
			const float Yo = Y - (1.f - In) * 8.f;
			Box(Out, L, G, X, Yo, W, 34.f, FLinearColor(0.004f, 0.006f, 0.008f, 0.78f * A));
			Box(Out, L + 1, G, X, Yo, 3.f, 34.f, BRUI::WithA(Th.Accent, A));
			Txt(Out, L + 2, G, T.Text, F, X + 22.f, Yo + 7.f, BRUI::WithA(Th.Text, A), 0.5f);
			Y += 42.f;
		}
		L += 4;
	}

	// ── FPS ─────────────────────────────────────────────────────────────────────────────────────────────────────────
	if (bShowFps)
	{
		const FSlateFontInfo F = BRUI::Font(TEXT("Bold"), 13, 60);
		const FString S = FString::Printf(TEXT("%d FPS   %.1f ms"), FMath::RoundToInt(FpsValue), FrameMs);
		const FLinearColor C = FpsValue >= 55.f ? Th.Good : (FpsValue >= 30.f ? Th.Accent : Th.Danger);
		Txt(Out, L, G, S, F, Layout.FpsLeft, Layout.FpsTop, BRUI::WithA(C, 0.9f), 0.8f);
		L += 2;
	}
	const_cast<SBRGameHud*>(this)->LastPaintMs = (FPlatformTime::Seconds() - T0) * 1000.0;
	return L;
}
