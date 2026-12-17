#include "UI/SBRGameHud.h"

#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Rendering/DrawElements.h"
#include "UI/SBRUITheme.h"
#include "HAL/IConsoleManager.h"

// W13 UI rollback switch: 0 = the campaign HUD layer is not drawn (the wave-6 mode panel shows the runtime's lines instead).
static TAutoConsoleVariable<int32> CVarBRCampHud(TEXT("br.ui.camp.Hud"), 1, TEXT("W13 UI: 1 (default) = campaign HUD layer (objectives, subtitles, judgments, damage FX); 0 = off"));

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
	for (int32 I = Judgments.Num() - 1; I >= 0; --I)
	{
		Judgments[I].Age += Dt;
		if (Judgments[I].Age > Judgments[I].Life) { Judgments.RemoveAt(I); }
	}
	CampFxAlpha += ((Camp.bActive ? 1.f : 0.f) - CampFxAlpha) * FMath::Min(1.f, Dt * 7.f);
	SubShownA += (((Camp.bActive && Camp.bSub) ? 1.f : 0.f) - SubShownA) * FMath::Min(1.f, Dt * 10.f);
	if (Camp.bDown) { Camp.DownT += Dt; } else { Camp.DownT = 0.f; }
	// objective changes flash their row for 2 s (new, done, failed): the player sees what changed without looking for it
	if (Camp.bActive && Camp.Title != ObjMission) { ObjMission = Camp.Title; ObjSeen.Reset(); ObjFlash.Reset(); }
	if (Camp.bActive)
	{
		for (const FCampObjective& O : Camp.Objectives)
		{
			const uint8* Prev = ObjSeen.Find(O.Text);
			if (!Prev || *Prev != O.State) { ObjSeen.Add(O.Text, O.State); ObjFlash.Add(O.Text, 0.f); }
		}
		for (TPair<FString, float>& F : ObjFlash) { F.Value += Dt; }
	}
	else if (Camp.Objectives.Num() == 0)
	{
		ObjSeen.Reset();
		ObjFlash.Reset();
	}
	WrapCampaign();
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

	const bool bCampLayer = CVarBRCampHud.GetValueOnGameThread() != 0 && Camp.bActive;
	if (bCampLayer) { L = PaintCampaignFx(G, Out, L, Size); }
	// ── mode panel (top right, under the time-of-day label) ─────────────────────────────────────────────────────────
	if (bCampLayer) { L = PaintCampaign(G, Out, L, Size); }
	else if (PanelAlpha > 0.01f && Lines.Num() > 0)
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

// ─── W13 UI: campaign layer ─────────────────────────────────────────────────────────────────────────────────────────
namespace
{
	TArray<FString> HudWrapWords(const FString& S, const FSlateFontInfo& F, float MaxW, float FirstW)
	{
		TArray<FString> Out;
		TArray<FString> Words;
		S.ParseIntoArray(Words, TEXT(" "), true);
		FString Cur;
		for (const FString& Wd : Words)
		{
			const FString Try = Cur.IsEmpty() ? Wd : Cur + TEXT(" ") + Wd;
			const float Lim = Out.Num() == 0 ? FirstW : MaxW;
			if (!Cur.IsEmpty() && MeasureW(Try, F) > Lim) { Out.Add(Cur); Cur = Wd; }
			else { Cur = Try; }
		}
		if (!Cur.IsEmpty() || Out.Num() == 0) { Out.Add(Cur); }
		return Out;
	}
	FString HudClock(float S, bool bTenths)
	{
		S = FMath::Max(0.f, S);
		const int32 M = FMath::FloorToInt(S / 60.f);
		const float R = S - M * 60.f;
		return bTenths ? FString::Printf(TEXT("%02d:%04.1f"), M, R) : FString::Printf(TEXT("%02d:%02d"), M, FMath::FloorToInt(R));
	}
	void HudLines(FSlateWindowElementList& L, int32 Layer, const FGeometry& G, const TArray<FVector2f>& P, const FLinearColor& C, float Th)
	{
		FSlateDrawElement::MakeLines(L, Layer, G.ToPaintGeometry(), P, ESlateDrawEffect::None, C, true, Th);
	}
	void HudEdge(FSlateWindowElementList& L, int32 Layer, const FGeometry& G, float X, float Y, float W, float H, const FLinearColor& C, int32 Side)
	{
		// Side 0 left, 1 right, 2 top, 3 bottom: opaque at the screen edge, clear inward
		const FLinearColor Z(C.R, C.G, C.B, 0.f);
		TArray<FSlateGradientStop> St;
		const bool bHorizEdge = Side >= 2;
		const float Len = bHorizEdge ? H : W;
		const bool bFromStart = Side == 0 || Side == 2;
		St.Add(FSlateGradientStop(bHorizEdge ? FVector2f(0.f, 0.f) : FVector2f(0.f, 0.f), bFromStart ? C : Z));
		St.Add(FSlateGradientStop(bHorizEdge ? FVector2f(0.f, Len) : FVector2f(Len, 0.f), bFromStart ? Z : C));
		FSlateDrawElement::MakeGradient(L, Layer, G.ToPaintGeometry(FVector2f(W, H), FSlateLayoutTransform(FVector2f(X, Y))), St, bHorizEdge ? Orient_Horizontal : Orient_Vertical, ESlateDrawEffect::None);
	}
}

void SBRGameHud::AddJudgment(const FString& Head, const FString& Points, const FString& Sub, const FLinearColor& C)
{
	FJudgeToast J;
	J.Head = Head;
	J.Points = Points;
	J.Sub = Sub;
	J.Color = C;
	Judgments.Add(J);
	if (Judgments.Num() > 3) { Judgments.RemoveAt(0); }
}

void SBRGameHud::WrapCampaign()
{
	if (!Camp.bActive) { return; }
	// objectives: re-wrap only when a text changes
	FString K;
	for (const FCampObjective& O : Camp.Objectives) { K += O.Text; K += TEXT("|"); }
	if (K != ObjKey || ObjWrapped.Num() != Camp.Objectives.Num())
	{
		ObjKey = K;
		ObjWrapped.Reset();
		const FSlateFontInfo F = BRUI::Font(TEXT("Regular"), 13, 10);
		for (const FCampObjective& O : Camp.Objectives) { ObjWrapped.Add(HudWrapWords(O.Text, F, 262.f, 262.f)); }
	}
	// subtitle
	const FString SK = Camp.SubTag + TEXT("|") + Camp.SubName + TEXT("|") + Camp.SubText;
	if (Camp.bSub && SK != SubKey)
	{
		SubKey = SK;
		const FSlateFontInfo FT = BRUI::Font(TEXT("Regular"), 19, 0);
		const FSlateFontInfo FN = BRUI::Font(TEXT("Bold"), 19, 30);
		const FSlateFontInfo FTag = BRUI::Font(TEXT("Bold"), 11, 120);
		SubPrefixW = 0.f;
		if (!Camp.SubTag.IsEmpty()) { SubPrefixW += MeasureW(Camp.SubTag, FTag) + 14.f + 10.f; }
		if (!Camp.SubName.IsEmpty()) { SubPrefixW += MeasureW(Camp.SubName.ToUpper() + TEXT(":"), FN) + 10.f; }
		const float MaxW = 1060.f;
		SubLines = HudWrapWords(Camp.SubText, FT, MaxW, MaxW - SubPrefixW);
	}
}

int32 SBRGameHud::PaintCampaignFx(const FGeometry& G, FSlateWindowElementList& Out, int32 L, const FVector2f& Size) const
{
	// damage vignette (health + a flash on each hit), suppression darkening, hit-direction arc
	const float Flash = FMath::Clamp(1.f - Camp.HitAge / 0.6f, 0.f, 1.f);
	const float Red = FMath::Clamp((1.f - Camp.Health01) * 0.5f + Flash * 0.35f, 0.f, 0.7f) * CampFxAlpha;
	const float Dark = FMath::Clamp(Camp.Suppression01, 0.f, 1.f) * 0.5f * CampFxAlpha;
	const float Ex = Size.X * 0.15f, Ey = Size.Y * 0.18f;
	if (Dark > 0.01f)
	{
		const FLinearColor C(0.f, 0.f, 0.f, Dark);
		HudEdge(Out, L, G, 0.f, 0.f, Ex * 1.3f, Size.Y, C, 0);
		HudEdge(Out, L, G, Size.X - Ex * 1.3f, 0.f, Ex * 1.3f, Size.Y, C, 1);
		HudEdge(Out, L, G, 0.f, 0.f, Size.X, Ey * 1.3f, C, 2);
		HudEdge(Out, L, G, 0.f, Size.Y - Ey * 1.3f, Size.X, Ey * 1.3f, C, 3);
	}
	if (Red > 0.01f)
	{
		const FLinearColor C(0.55f, 0.f, 0.f, Red);
		HudEdge(Out, L + 1, G, 0.f, 0.f, Ex, Size.Y, C, 0);
		HudEdge(Out, L + 1, G, Size.X - Ex, 0.f, Ex, Size.Y, C, 1);
		HudEdge(Out, L + 1, G, 0.f, 0.f, Size.X, Ey, C, 2);
		HudEdge(Out, L + 1, G, 0.f, Size.Y - Ey, Size.X, Ey, C, 3);
	}
	const float ArcA = FMath::Clamp(1.f - Camp.HitAge / 1.6f, 0.f, 1.f) * CampFxAlpha;
	if (ArcA > 0.01f)
	{
		const FVector2f C(Size.X * 0.5f, Size.Y * 0.5f);
		const float R = Size.Y * 0.17f;
		TArray<FVector2f> P;
		TArray<FVector2f> P2;
		for (int32 I = 0; I <= 16; ++I)
		{
			const float A = FMath::DegreesToRadians(Camp.HitYawDeg - 30.f + 60.f * I / 16.f);
			P.Add(C + FVector2f(FMath::Sin(A), -FMath::Cos(A)) * R);
			P2.Add(C + FVector2f(FMath::Sin(A), -FMath::Cos(A)) * (R + 12.f));
		}
		HudLines(Out, L + 2, G, P, FLinearColor(1.f, 0.12f, 0.06f, 0.95f * ArcA), 9.f);
		HudLines(Out, L + 2, G, P2, FLinearColor(1.f, 0.2f, 0.12f, 0.45f * ArcA), 3.f);
	}
	return L + 3;
}

int32 SBRGameHud::PaintCampaign(const FGeometry& G, FSlateWindowElementList& Out, int32 L, const FVector2f& Size) const
{
	const BRUI::FTheme& Th = BRUI::Get();
	const float A = CampFxAlpha;

	// ── mission header + objective tracker (top right, where the mode panel sits) ─────────────────────────────────
	{
		const float W = FMath::Max(Layout.PanelWidth, 360.f);
		const float X = Size.X - Layout.PanelRight - W;
		const float Y = Layout.PanelTop;
		const FSlateFontInfo FHead = BRUI::Font(TEXT("Bold"), 11, 200);
		const FSlateFontInfo FClock = BRUI::Font(TEXT("Bold"), 14, 40);
		const FSlateFontInfo FObj = BRUI::Font(TEXT("Regular"), 13, 10);
		const FSlateFontInfo FProg = BRUI::Font(TEXT("Bold"), 13, 20);
		const FSlateFontInfo FLabel = BRUI::Font(TEXT("Regular"), 11, 60);
		const FSlateFontInfo FValue = BRUI::Font(TEXT("Bold"), 13, 20);
		float H = 40.f;
		for (int32 I = 0; I < Camp.Objectives.Num(); ++I) { H += 8.f + 19.f * (ObjWrapped.IsValidIndex(I) ? ObjWrapped[I].Num() : 1); }
		H += (Camp.bModeLines && Lines.Num() > 0) ? 10.f + 22.f * Lines.Num() : 0.f;
		H += 8.f;
		Box(Out, L, G, X, Y, W, H, FLinearColor(0.004f, 0.006f, 0.008f, 0.62f * A));
		Box(Out, L + 1, G, X, Y, W, 2.f, BRUI::WithA(Th.Accent, 0.9f * A));
		Txt(Out, L + 2, G, Camp.Title.ToUpper(), FHead, X + 14.f, Y + 12.f, BRUI::WithA(Th.Accent, A), 0.f);
		const FString Clk = HudClock(Camp.ClockS, false);
		Txt(Out, L + 2, G, Clk, FClock, X + W - 14.f - MeasureW(Clk, FClock), Y + 9.f, BRUI::WithA(Th.Text, A), 0.f);
		Box(Out, L + 1, G, X + 14.f, Y + 34.f, W - 28.f, 1.f, BRUI::WithA(Th.Line, 0.12f * A));
		float Cy = Y + 44.f;
		for (int32 I = 0; I < Camp.Objectives.Num(); ++I)
		{
			const FCampObjective& O = Camp.Objectives[I];
			const float Bx = X + 15.f, By = Cy + 4.f, Bs = 11.f;
			FLinearColor TC = O.State == 1 ? BRUI::WithA(Th.Dim, 0.85f * A) : (O.State == 2 ? BRUI::WithA(Th.Danger, 0.9f * A) : BRUI::WithA(Th.Text, A));
			if (O.State == 1)
			{
				Box(Out, L + 2, G, Bx, By, Bs, Bs, BRUI::WithA(Th.Good, 0.95f * A));
				HudLines(Out, L + 3, G, {FVector2f(Bx + 2.5f, By + 5.5f), FVector2f(Bx + 4.8f, By + 8.3f), FVector2f(Bx + 9.f, By + 2.8f)}, FLinearColor(0.02f, 0.04f, 0.02f, A), 2.f);
			}
			else
			{
				const FLinearColor BC = O.State == 2 ? BRUI::WithA(Th.Danger, A) : BRUI::WithA(O.bOptional ? Th.Dim : Th.Accent, A);
				HudLines(Out, L + 2, G, {FVector2f(Bx, By), FVector2f(Bx + Bs, By), FVector2f(Bx + Bs, By + Bs), FVector2f(Bx, By + Bs), FVector2f(Bx, By)}, BC, 1.5f);
				if (O.State == 2)
				{
					HudLines(Out, L + 3, G, {FVector2f(Bx + 2.5f, By + 2.5f), FVector2f(Bx + Bs - 2.5f, By + Bs - 2.5f)}, BC, 1.8f);
					HudLines(Out, L + 3, G, {FVector2f(Bx + Bs - 2.5f, By + 2.5f), FVector2f(Bx + 2.5f, By + Bs - 2.5f)}, BC, 1.8f);
				}
			}
			const int32 NL = ObjWrapped.IsValidIndex(I) ? ObjWrapped[I].Num() : 0;
			if (const float* Fl = ObjFlash.Find(O.Text))
			{
				const float Fa = FMath::Clamp(1.f - *Fl / 2.f, 0.f, 1.f) * (0.6f + 0.4f * FMath::Abs(FMath::Sin(*Fl * 6.f)));
				if (Fa > 0.01f)
				{
					const FLinearColor FC = O.State == 1 ? Th.Good : (O.State == 2 ? Th.Danger : Th.Accent);
					Box(Out, L + 1, G, X + 4.f, Cy - 3.f, W - 8.f, 19.f * FMath::Max(1, NL) + 6.f, BRUI::WithA(FC, 0.22f * Fa * A));
				}
			}
			for (int32 J = 0; J < NL; ++J) { Txt(Out, L + 2, G, ObjWrapped[I][J], FObj, X + 34.f, Cy + J * 19.f, TC, 0.4f); }
			if (NL > 0 && O.State == 1) { Box(Out, L + 4, G, X + 34.f, Cy + 9.f, FMath::Min(MeasureW(ObjWrapped[I][0], FObj), W - 110.f), 1.f, BRUI::WithA(Th.Dim, 0.6f * A)); }
			if (O.Count > 0)
			{
				const FString Pr = FString::Printf(TEXT("%d / %d"), FMath::Min(O.Progress, O.Count), O.Count);
				Txt(Out, L + 2, G, Pr, FProg, X + W - 14.f - MeasureW(Pr, FProg), Cy, O.State == 1 ? BRUI::WithA(Th.Good, A) : BRUI::WithA(Th.Text, A), 0.4f);
			}
			Cy += 8.f + 19.f * FMath::Max(1, NL);
		}
		if (Camp.bModeLines && Lines.Num() > 0)
		{
			Cy += 4.f;
			Box(Out, L + 1, G, X + 14.f, Cy, W - 28.f, 1.f, BRUI::WithA(Th.Line, 0.12f * A));
			Cy += 6.f;
			for (const FBRHudLine& Ln : Lines)
			{
				const FString Val = Ln.Value.ToString();
				FLinearColor C = Ln.Color; C.A *= A;
				Txt(Out, L + 2, G, Ln.Label.ToString().ToUpper(), FLabel, X + 14.f, Cy + 3.f, BRUI::WithA(Th.Dim, A), 0.f);
				Txt(Out, L + 2, G, Val, FValue, X + W - 14.f - MeasureW(Val, FValue), Cy + 1.f, C);
				Cy += 22.f;
			}
		}
		L += 6;
	}

	// ── big countdown (top centre, below the toasts) ─────────────────────────────────────────────────────────────
	if (Camp.bTimer)
	{
		const FSlateFontInfo FLab = BRUI::Font(TEXT("Bold"), 11, 240);
		const FSlateFontInfo FBig = BRUI::Font(TEXT("Bold"), 40, 40);
		const float Y = Layout.ToastTop + 42.f * Toasts.Num() + 14.f;
		const bool bLow = Camp.TimerS < 10.f;
		const float Pulse = bLow ? 0.75f + 0.25f * FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 9.f) : 1.f;
		const FString Lab = Camp.TimerLabel.ToUpper();
		const FString Val = HudClock(Camp.TimerS, true);
		const float Wl = MeasureW(Lab, FLab), Wv = MeasureW(Val, FBig);
		const float Bw = FMath::Max(Wl, Wv) + 48.f;
		Box(Out, L, G, Size.X * 0.5f - Bw * 0.5f, Y, Bw, 84.f, FLinearColor(0.004f, 0.006f, 0.008f, 0.55f * A));
		Box(Out, L + 1, G, Size.X * 0.5f - Bw * 0.5f, Y, Bw, 2.f, BRUI::WithA(bLow ? Th.Danger : Th.Accent, 0.9f * A));
		Txt(Out, L + 2, G, Lab, FLab, Size.X * 0.5f - Wl * 0.5f, Y + 10.f, BRUI::WithA(bLow ? Th.Danger : Th.Dim, A), 0.f);
		Txt(Out, L + 2, G, Val, FBig, Size.X * 0.5f - Wv * 0.5f, Y + 24.f, BRUI::WithA(bLow ? Th.Danger : Th.Text, A * Pulse), 0.7f);
		L += 4;
	}

	// ── judgment toasts (under the crosshair) ───────────────────────────────────────────────────────────────────
	{
		const FSlateFontInfo FHead = BRUI::Font(TEXT("Bold"), 16, 140);
		const FSlateFontInfo FSub = BRUI::Font(TEXT("Regular"), 12, 20);
		float Y = Size.Y * 0.5f + 70.f;
		for (int32 I = Judgments.Num() - 1; I >= 0; --I)
		{
			const FJudgeToast& J = Judgments[I];
			const float In = FMath::Clamp(J.Age / 0.15f, 0.f, 1.f);
			const float OutA = FMath::Clamp((J.Life - J.Age) / 0.5f, 0.f, 1.f);
			const float Ja = In * OutA;
			const FString Head = J.Head + TEXT("   ") + J.Points;
			const float Wh = MeasureW(Head, FHead);
			const float Ws = J.Sub.IsEmpty() ? 0.f : MeasureW(J.Sub, FSub);
			const float Bw = FMath::Max(Wh, Ws) + 36.f;
			const float Bh = J.Sub.IsEmpty() ? 34.f : 52.f;
			const float X = Size.X * 0.5f - Bw * 0.5f;
			const float Yo = Y + (1.f - In) * 10.f;
			Box(Out, L, G, X, Yo, Bw, Bh, FLinearColor(0.004f, 0.006f, 0.008f, 0.66f * Ja));
			Box(Out, L + 1, G, X, Yo, 3.f, Bh, BRUI::WithA(J.Color, Ja));
			Txt(Out, L + 2, G, Head, FHead, Size.X * 0.5f - Wh * 0.5f, Yo + 6.f, BRUI::WithA(J.Color, Ja), 0.6f);
			if (!J.Sub.IsEmpty()) { Txt(Out, L + 2, G, J.Sub, FSub, Size.X * 0.5f - Ws * 0.5f, Yo + 30.f, BRUI::WithA(Th.Dim, Ja), 0.5f); }
			Y += Bh + 6.f;
		}
		L += 4;
	}

	// ── subtitles (bottom centre, above the shot line) ──────────────────────────────────────────────────────────
	if (SubShownA > 0.01f && SubLines.Num() > 0 && !SubKey.IsEmpty())
	{
		const float Sa = SubShownA * FMath::Clamp(Camp.SubAlpha, 0.f, 1.f);
		const FSlateFontInfo FT = BRUI::Font(TEXT("Regular"), 19, 0);
		const FSlateFontInfo FN = BRUI::Font(TEXT("Bold"), 19, 30);
		const FSlateFontInfo FTag = BRUI::Font(TEXT("Bold"), 11, 120);
		const float Lh = 31.f;
		const float Bottom = Size.Y - 150.f;
		const float Top = Bottom - Lh * SubLines.Num();
		float MaxW = 0.f;
		TArray<float, TInlineAllocator<4>> Ws;
		for (int32 I = 0; I < SubLines.Num(); ++I)
		{
			const float Wl = MeasureW(SubLines[I], FT) + (I == 0 ? SubPrefixW : 0.f);
			Ws.Add(Wl);
			MaxW = FMath::Max(MaxW, Wl);
		}
		Box(Out, L, G, Size.X * 0.5f - MaxW * 0.5f - 18.f, Top - 8.f, MaxW + 36.f, Lh * SubLines.Num() + 14.f, FLinearColor(0.f, 0.f, 0.f, 0.46f * Sa));
		for (int32 I = 0; I < SubLines.Num(); ++I)
		{
			float X = Size.X * 0.5f - Ws[I] * 0.5f;
			const float Y = Top + Lh * I;
			if (I == 0)
			{
				if (!Camp.SubTag.IsEmpty())
				{
					const float Tw = MeasureW(Camp.SubTag, FTag);
					Box(Out, L + 1, G, X, Y + 5.f, Tw + 14.f, 20.f, FLinearColor(1.f, 1.f, 1.f, 0.14f * Sa));
					Txt(Out, L + 2, G, Camp.SubTag, FTag, X + 7.f, Y + 7.f, FLinearColor(0.85f, 0.88f, 0.92f, Sa), 0.f);
					X += Tw + 14.f + 10.f;
				}
				if (!Camp.SubName.IsEmpty())
				{
					const FString N = Camp.SubName.ToUpper() + TEXT(":");
					Txt(Out, L + 2, G, N, FN, X, Y, BRUI::WithA(Camp.SubColor, Sa), 0.8f);
					X += MeasureW(N, FN) + 10.f;
				}
			}
			Txt(Out, L + 2, G, SubLines[I], FT, X, Y, FLinearColor(1.f, 1.f, 1.f, Sa), 0.8f);
		}
		L += 4;
	}

	// ── verbal-command hint (bottom right, above the ammo panel) ────────────────────────────────────────────────
	if (Camp.bHint && Camp.bActive)
	{
		const FSlateFontInfo FK = BRUI::Font(TEXT("Bold"), 12, 40);
		const FSlateFontInfo FD = BRUI::Font(TEXT("Regular"), 13, 20);
		const float Wk = MeasureW(Camp.HintKeys, FK), Wd = MeasureW(Camp.HintText, FD);
		const float Bw = Wk + Wd + 18.f + 14.f + 22.f;
		const float X = Size.X - 40.f - Bw, Y = Size.Y - 210.f;
		const float Ha = A * (0.85f + 0.15f * FMath::Sin(static_cast<float>(FPlatformTime::Seconds()) * 3.f));
		Box(Out, L, G, X, Y, Bw, 32.f, FLinearColor(0.004f, 0.006f, 0.008f, 0.62f * Ha));
		Box(Out, L + 1, G, X, Y, 3.f, 32.f, BRUI::WithA(Th.Accent, Ha));
		Box(Out, L + 1, G, X + 12.f, Y + 6.f, Wk + 14.f, 20.f, FLinearColor(1.f, 1.f, 1.f, 0.14f * Ha));
		Txt(Out, L + 2, G, Camp.HintKeys, FK, X + 19.f, Y + 8.f, BRUI::WithA(Th.Text, Ha), 0.f);
		Txt(Out, L + 2, G, Camp.HintText, FD, X + 12.f + Wk + 14.f + 10.f, Y + 6.f, BRUI::WithA(Th.Text, Ha), 0.5f);
		L += 3;
	}

	// ── AGENT DOWN / end-of-mission banner ──────────────────────────────────────────────────────────────────────
	const float DownA = Camp.bDown ? FMath::Clamp(Camp.DownT / 1.2f, 0.f, 1.f) : 0.f;
	const float BanA = FMath::Max(DownA, FMath::Clamp(Camp.EndFade, 0.f, 1.f));
	if (BanA > 0.01f)
	{
		const bool bFail = Camp.bDown || Camp.bEndFail;
		Box(Out, L, G, 0.f, 0.f, Size.X, Size.Y, bFail ? FLinearColor(0.06f, 0.0f, 0.0f, 0.72f * BanA) : FLinearColor(0.f, 0.f, 0.f, 0.55f * BanA));
		const FString Ttl = (Camp.bDown && Camp.EndTitle.IsEmpty()) ? FString(TEXT("AGENT DOWN")) : Camp.EndTitle;
		const FSlateFontInfo FT = BRUI::Font(TEXT("Bold"), 50, 320);
		const FSlateFontInfo FS = BRUI::Font(TEXT("Regular"), 16, 40);
		const float Wt = MeasureW(Ttl, FT);
		const float Y = Size.Y * 0.40f;
		Txt(Out, L + 1, G, Ttl, FT, Size.X * 0.5f - Wt * 0.5f, Y, bFail ? FLinearColor(0.93f, 0.25f, 0.2f, BanA) : BRUI::WithA(Th.Accent, BanA), 0.7f);
		Box(Out, L + 1, G, Size.X * 0.5f - 60.f, Y + 78.f, 120.f, 2.f, bFail ? FLinearColor(0.93f, 0.25f, 0.2f, 0.8f * BanA) : BRUI::WithA(Th.Accent, 0.8f * BanA));
		if (!Camp.EndSub.IsEmpty())
		{
			const float Ws = MeasureW(Camp.EndSub, FS);
			Txt(Out, L + 1, G, Camp.EndSub, FS, Size.X * 0.5f - Ws * 0.5f, Y + 92.f, BRUI::WithA(Th.Text, BanA), 0.6f);
		}
		L += 3;
	}
	return L;
}
