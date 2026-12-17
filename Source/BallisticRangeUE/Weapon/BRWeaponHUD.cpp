#include "Weapon/BRWeaponHUD.h"
#include "Melee/BRMeleeComponent.h"

#include "BallisticsSubsystem.h"
#include "BRAmmo.h"
#include "Weapon/BRGunData.h"
#include "Camera/CameraComponent.h"
#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Lighting/BRTimeOfDay.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRShotSubsystem.h"
#include "Weapon/BRViewmodelComponent.h"
#include "Weapon/BRWeaponCharacter.h"
#include "Weapon/BRWeaponTypes.h"

static TAutoConsoleVariable<float> CVarScopeDecode(TEXT("br.scope.Decode"), 0.0f, TEXT("Scope RT sample is display-encoded (1) or linear (0, the sRGB render target decodes on sampling)."));
static TAutoConsoleVariable<float> CVarScopeSharp(TEXT("br.scope.Sharp"), 0.45f, TEXT("Scope image unsharp-mask strength."));
static TAutoConsoleVariable<float> CVarScopeContrast(TEXT("br.scope.Contrast"), 1.04f, TEXT("Scope image contrast (display space)."));
static TAutoConsoleVariable<float> CVarScopeSat(TEXT("br.scope.Sat"), 1.08f, TEXT("Scope image saturation."));
static TAutoConsoleVariable<float> CVarScopeGlare(TEXT("br.scope.Glare"), 1.0f, TEXT("Scope sun glare / flare gain."));
static TAutoConsoleVariable<float> CVarScopeMirage(TEXT("br.scope.Mirage"), 1.0f, TEXT("Heat shimmer gain in the scope (high power, daylight)."));
static TAutoConsoleVariable<int32> CVarCrosshair(TEXT("br.hud.Crosshair"), 1, TEXT("Hip crosshair (small, hip only): 1 on, 0 off."));
// W12 SWEEP: rollback switch of the HUD text-overlap fixes (shot line between the panels without internal object names, measured
// dope rows, no gun dope panel while the katana is drawn)
static TAutoConsoleVariable<int32> CVarHudFit(TEXT("br.hud.Fit"), 1, TEXT("W12 SWEEP: 1 (default) = HUD texts fit their slots (shot line between the panels, measured DROP / ammo rows, no gun dope with the katana); 0 = old layout."));
static TAutoConsoleVariable<float> CVarScopeParallax(TEXT("br.scope.Parallax"), 0.12f, TEXT("Image shift vs. the reticle per eyebox offset (lens radii)."));

namespace
{
const FLinearColor GWhite(0.94f, 0.95f, 0.93f, 1.0f);
const FLinearColor GDim(0.80f, 0.82f, 0.82f, 0.62f);
const FLinearColor GGold(1.0f, 0.80f, 0.36f, 1.0f);
const FLinearColor GRed(1.0f, 0.36f, 0.28f, 1.0f);
constexpr float GQuad = 1.2f;   // lens quad half-size in lens radii (room for the eyepiece housing)

FString Upper(const FString& S) { return S.ToUpper(); }
}

// ─── text helpers ───────────────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponHUD::Text(const FString& S, float X, float Y, const FLinearColor& Col, float Scale, bool bShadow)
{
	if (!Canvas)
	{
		return;
	}
	UFont* Font = GEngine ? GEngine->GetSmallFont() : nullptr;
	FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(S), Font, Col);
	Item.Scale = FVector2D(Scale, Scale);
	if (bShadow)
	{
		Item.EnableShadow(FLinearColor(0, 0, 0, 0.85f), FVector2D(1, 1));
	}
	Canvas->DrawItem(Item);
}

float ABRWeaponHUD::MeasureR(const FString& S, float Px, const TCHAR* Face, int32 Spacing) const
{
	// legacy-size canvas metrics scaled to the requested size (+ letter spacing): no SlateCore link needed
	if (Roboto && Canvas && Roboto->LegacyFontSize > 0)
	{
		float Xl = 0.0f, Yl = 0.0f;
		Canvas->TextSize(Roboto, S, Xl, Yl);
		const float Size = Px * Sc * 0.75f;
		return Xl * Size / Roboto->LegacyFontSize * (FCString::Strcmp(Face, TEXT("Bold")) == 0 ? 1.04f : 1.0f) + S.Len() * Spacing * 0.001f * Size * 96.0f / 72.0f;
	}
	return S.Len() * Px * Sc * 0.55f;
}

namespace
{
FSlateFontInfo MakeFont(const UFont* F, float Size, const TCHAR* Face, int32 Spacing)
{
	FSlateFontInfo Fi = F->GetLegacySlateFontInfo();
	Fi.Size = Size;
	Fi.TypefaceFontName = FName(Face);
	Fi.LetterSpacing = Spacing;
	return Fi;
}
}

float ABRWeaponHUD::TextR(const FString& S, float X, float Y, float Px, const FLinearColor& Col, int32 Align, const TCHAR* Face, int32 Spacing, float ShadowA)
{
	if (!Canvas || S.IsEmpty() || Col.A <= 0.004f)
	{
		return 0.0f;
	}
	if (!Roboto)
	{
		Text(S, X, Y, Col, Px / 14.0f * Sc);
		return S.Len() * Px * Sc * 0.55f;
	}
	const FSlateFontInfo Fi = MakeFont(Roboto, FMath::Max(1.0f, Px * Sc * 0.75f), Face, Spacing);
	const float Wd = Align != 0 ? MeasureR(S, Px, Face, Spacing) : 0.0f;
	const float X0 = Align == 1 ? X - Wd * 0.5f : (Align == 2 ? X - Wd : X);
	FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(X0), FMath::RoundToFloat(Y)), FText::FromString(S), Fi, Col);
	if (ShadowA > 0.0f)
	{
		Item.EnableShadow(FLinearColor(0.0f, 0.0f, 0.0f, ShadowA * Col.A), FVector2D(1.0f, 1.0f) * FMath::Max(1.0f, Sc));
	}
	Canvas->DrawItem(Item);
	return Wd > 0.0f ? Wd : static_cast<float>(Item.DrawnSize.X);
}

void ABRWeaponHUD::Circle(float Cx, float Cy, float R, const FLinearColor& Col, float Thick, int32 Seg)
{
	for (int32 I = 0; I < Seg; ++I)
	{
		const float A0 = 2.0f * PI * I / Seg, A1 = 2.0f * PI * (I + 1) / Seg;
		DrawLine(Cx + R * FMath::Cos(A0), Cy + R * FMath::Sin(A0), Cx + R * FMath::Cos(A1), Cy + R * FMath::Sin(A1), Col, Thick);
	}
}

// ─── full-screen scope (V) ──────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponHUD::DrawScope(ABRWeaponCharacter* C)
{
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const float Cx = W * 0.5f, Cy = H * 0.5f;
	const float Rpx = H * 0.5f * C->ScopeCircleFrac;
	if (!MaskMid)
	{
		if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_ScopeMask.M_BR_ScopeMask"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			MaskMid = UMaterialInstanceDynamic::Create(M, this);
		}
	}
	if (MaskMid)
	{
		MaskMid->SetScalarParameterValue(TEXT("Aspect"), W / FMath::Max(1.0f, H));
		MaskMid->SetScalarParameterValue(TEXT("Radius"), C->ScopeCircleFrac * 0.5f);
		DrawMaterialSimple(MaskMid, 0, 0, W, H);
	}
	else
	{
		const FLinearColor Blk(0, 0, 0, 1);
		DrawRect(Blk, 0, 0, Cx - Rpx, H);
		DrawRect(Blk, Cx + Rpx, 0, W - (Cx + Rpx), H);
	}
	// FFP MRAD reticle: pixel offset of an angle a = Rpx * tan(a) / tan(trueFov / 2)
	const float HalfTrue = FMath::DegreesToRadians(C->GetTrueFovDeg()) * 0.5f;
	const float PxPerMrad = Rpx * 0.001f / FMath::Tan(HalfTrue);
	const FLinearColor Ink(0.02f, 0.02f, 0.02f, 1.0f);
	const float Thin = FMath::Clamp(PxPerMrad * 0.035f, 1.0f, 2.0f);
	const float PostGap = 10.0f * PxPerMrad;
	DrawLine(Cx - FMath::Min(PostGap, Rpx), Cy, Cx + FMath::Min(PostGap, Rpx), Cy, Ink, Thin);
	DrawLine(Cx, Cy - FMath::Min(PostGap, Rpx), Cx, Cy + FMath::Min(PostGap, Rpx), Ink, Thin);
	if (PostGap < Rpx)
	{
		const float Thick = FMath::Max(3.0f, Thin * 3.0f);
		DrawLine(Cx - Rpx, Cy, Cx - PostGap, Cy, Ink, Thick);
		DrawLine(Cx + PostGap, Cy, Cx + Rpx, Cy, Ink, Thick);
		DrawLine(Cx, Cy + PostGap, Cx, Cy + Rpx, Ink, Thick);
		DrawLine(Cx, Cy - Rpx, Cx, Cy - PostGap, Ink, Thick);
	}
	for (int32 M = 1; M <= 10; ++M)
	{
		const float D = M * PxPerMrad;
		if (D > Rpx)
		{
			break;
		}
		const float L = (M % 5 == 0) ? 9.0f : 5.0f;
		DrawLine(Cx + D, Cy - L, Cx + D, Cy + L, Ink, Thin);
		DrawLine(Cx - D, Cy - L, Cx - D, Cy + L, Ink, Thin);
		DrawLine(Cx - L, Cy + D, Cx + L, Cy + D, Ink, Thin);
		DrawLine(Cx - L, Cy - D, Cx + L, Cy - D, Ink, Thin);
		if (PxPerMrad > 7.0f)
		{
			const float Hd = (M - 0.5f) * PxPerMrad;
			DrawLine(Cx + Hd, Cy - 2.5f, Cx + Hd, Cy + 2.5f, Ink, Thin);
			DrawLine(Cx - Hd, Cy - 2.5f, Cx - Hd, Cy + 2.5f, Ink, Thin);
			DrawLine(Cx - 2.5f, Cy + Hd, Cx + 2.5f, Cy + Hd, Ink, Thin);
		}
		if (M % 2 == 0 && PxPerMrad > 12.0f)
		{
			TextR(FString::FromInt(M), Cx + D, Cy + 12.0f, 11.0f, Ink, 1, TEXT("Regular"), 0, 0.0f);
			TextR(FString::FromInt(M), Cx + 14.0f, Cy + D - 7.0f * Sc, 11.0f, Ink, 0, TEXT("Regular"), 0, 0.0f);
		}
	}
	DrawRect(C->bReticleIllum ? FLinearColor(1.0f, 0.1f, 0.05f, 1.0f) : Ink, Cx - 1.5f, Cy - 1.5f, 3.0f, 3.0f);
}

// ─── through-the-lens scope ─────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponHUD::DrawLens(ABRWeaponCharacter* C)
{
	if (!LensMid)
	{
		if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/BRWeapons/Materials/M_BR_ScopeLens.M_BR_ScopeLens"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			LensMid = UMaterialInstanceDynamic::Create(M, this);
		}
	}
	FVector2D Cp, Eye;
	float R;
	C->GetScopeLens(Cp, R, Eye);
	if (!LensMid || !C->ScopeRT || R < 4.0f)
	{
		return;
	}
	const float HalfTrue = FMath::DegreesToRadians(C->GetTrueFovDeg()) * 0.5f;
	// lens radii per mrad. FFP: 1 mrad on the reticle = 1 mrad downrange at every magnification. SFP (W6): the reticle keeps one
	// size, true only at the optic's reference magnification (RefMag, else its minimum)
	const FBROpticDef& Op = C->GetOptic();
	float RefHalf = HalfTrue;
	if (!Op.bFfp && Op.TrueFovDegAtMin > 0.0f)
	{
		const float Rm = FMath::Clamp(Op.RefMag > 0.0f ? Op.RefMag : Op.MagMin, Op.MagMin, Op.MagMax);
		RefHalf = FMath::DegreesToRadians(Op.TrueFovDegAtMin * Op.MagMin / Rm) * 0.5f;
	}
	const float RadPerMrad = 0.001f / FMath::Tan(RefHalf);
	const bool bLpvo = Op.Reticle == 1;
	// sun relative to the optical axis (camera = eye on the axis at full ADS): lens coordinates, glare strength
	FVector SunDir = FVector::UpVector;
	FLinearColor SunCol = FLinearColor::Black;
	float SunVis = 0.0f;
	FLinearColor SunL(0.0f, 0.0f, 0.0f, 0.0f);
	if (C->GetSun(SunDir, SunCol, SunVis) && C->Camera)
	{
		const FVector S = C->Camera->GetComponentTransform().InverseTransformVectorNoScale(SunDir);
		if (S.X > 0.05)
		{
			const float Th = FMath::Acos(FMath::Clamp(static_cast<float>(S.X), -1.0f, 1.0f));
			const float Lx = static_cast<float>(S.Y / S.X) / FMath::Tan(HalfTrue);
			const float Ly = -static_cast<float>(S.Z / S.X) / FMath::Tan(HalfTrue);
			const float Up = SunDir.Z > -0.02 ? 1.0f : 0.0f;
			const float G = FMath::Square(1.0f - FMath::SmoothStep(0.0f, FMath::DegreesToRadians(28.0f), Th)) * SunVis * Up * CVarScopeGlare.GetValueOnGameThread();
			const float InF = (1.0f - FMath::SmoothStep(HalfTrue * 0.9f, HalfTrue * 1.6f, Th)) * SunVis * Up;
			SunL = FLinearColor(FMath::Clamp(Lx, -40.0f, 40.0f), FMath::Clamp(Ly, -40.0f, 40.0f), G, InF);
		}
	}
	LensMid->SetTextureParameterValue(TEXT("Tex"), C->ScopeRT);
	LensMid->SetScalarParameterValue(TEXT("RadPerMrad"), RadPerMrad);
	LensMid->SetScalarParameterValue(TEXT("Illum"), C->bReticleIllum ? 1.0f : 0.0f);
	LensMid->SetScalarParameterValue(TEXT("Opacity"), FMath::SmoothStep(0.3f, 0.55f, C->GetAds()));
	LensMid->SetScalarParameterValue(TEXT("Quad"), GQuad);
	LensMid->SetScalarParameterValue(TEXT("Reticle"), bLpvo ? 1.0f : 0.0f);
	LensMid->SetScalarParameterValue(TEXT("Decode"), CVarScopeDecode.GetValueOnGameThread());
	LensMid->SetScalarParameterValue(TEXT("Sharp"), CVarScopeSharp.GetValueOnGameThread());
	LensMid->SetScalarParameterValue(TEXT("Contrast"), CVarScopeContrast.GetValueOnGameThread());
	LensMid->SetScalarParameterValue(TEXT("Saturation"), CVarScopeSat.GetValueOnGameThread());
	LensMid->SetScalarParameterValue(TEXT("Parallax"), CVarScopeParallax.GetValueOnGameThread());
	LensMid->SetScalarParameterValue(TEXT("Texel"), 1.0f / FMath::Max(64, C->ScopeRT->SizeX));
	LensMid->SetVectorParameterValue(TEXT("EyeOffset"), FLinearColor(Eye.X, Eye.Y, 0.0f, 0.0f));
	LensMid->SetVectorParameterValue(TEXT("Sun"), SunL);
	// mirage: grows with magnification, needs a sun well up (ground heating); never at dusk / dawn
	LensMid->SetScalarParameterValue(TEXT("Mirage"), CVarScopeMirage.GetValueOnGameThread() * FMath::SmoothStep(7.0f, 25.0f, C->GetScopeMag()) *
	                                                 FMath::SmoothStep(0.1f, 0.6f, static_cast<float>(SunDir.Z)) * (SunCol.GetLuminance() > 1000.0f ? 1.0f : 0.0f));
	DrawMaterialSimple(LensMid, Cp.X - R * GQuad, Cp.Y - R * GQuad, 2.0f * R * GQuad, 2.0f * R * GQuad);
	// FFP subtension numbers on the long-range reticle (2 / 4 / 6 / 8 mil), only when they have room
	const float PxPerMrad = R * RadPerMrad;
	if (!bLpvo && C->GetAds() > 0.9f && PxPerMrad > 13.0f)
	{
		const FLinearColor Ink(0.015f, 0.015f, 0.015f, 0.95f);
		const float Fs = FMath::Clamp(PxPerMrad * 0.5f / Sc, 9.0f, 12.0f);
		for (int32 M = 2; M <= 8; M += 2)
		{
			const float D = M * PxPerMrad;
			if (D > R * 0.92f)
			{
				break;
			}
			TextR(FString::FromInt(M), Cp.X + D, Cp.Y - 0.85f * PxPerMrad - Fs * Sc * 1.25f, Fs, Ink, 1, TEXT("Bold"), 0, 0.0f);
			TextR(FString::FromInt(M), Cp.X - D, Cp.Y - 0.85f * PxPerMrad - Fs * Sc * 1.25f, Fs, Ink, 1, TEXT("Bold"), 0, 0.0f);
			TextR(FString::FromInt(M), Cp.X - 0.85f * PxPerMrad - 2.0f, Cp.Y + D - Fs * Sc * 0.62f, Fs, Ink, 2, TEXT("Bold"), 0, 0.0f);
		}
	}
}

// ─── HUD widgets ────────────────────────────────────────────────────────────────────────────────────────────────────
void ABRWeaponHUD::DrawCrosshair(ABRWeaponCharacter* C)
{
	const float A = 1.0f - FMath::SmoothStep(0.04f, 0.3f, C->GetAds());
	if (A <= 0.01f || C->IsScopeView() || CVarCrosshair.GetValueOnGameThread() == 0)
	{
		return;
	}
	const float Cx = Canvas->SizeX * 0.5f, Cy = Canvas->SizeY * 0.5f;
	const float Sp = C->GetHipSpread();
	const float Gap = (7.0f + 26.0f * Sp) * Sc, Len = 7.0f * Sc, Th = FMath::Max(1.5f, 2.0f * Sc);
	const FLinearColor Col(0.95f, 0.96f, 0.94f, 0.85f * A), Sh(0.0f, 0.0f, 0.0f, 0.45f * A);
	const float D = FMath::Max(2.0f, 3.0f * Sc);
	DrawRect(Sh, Cx - D * 0.5f - 1.0f, Cy - D * 0.5f - 1.0f, D + 2.0f, D + 2.0f);
	DrawRect(Col, Cx - D * 0.5f, Cy - D * 0.5f, D, D);
	const float Ta = A * (0.35f + 0.65f * FMath::Clamp(Sp * 3.0f, 0.0f, 1.0f));   // ticks show mostly while moving / firing
	const FLinearColor Tc(0.95f, 0.96f, 0.94f, 0.7f * Ta), Ts(0.0f, 0.0f, 0.0f, 0.35f * Ta);
	for (int32 I = 0; I < 4; ++I)
	{
		const float Dx = I == 0 ? 1.0f : (I == 1 ? -1.0f : 0.0f), Dy = I == 2 ? 1.0f : (I == 3 ? -1.0f : 0.0f);
		const float X0 = Cx + Dx * Gap, Y0 = Cy + Dy * Gap, X1 = Cx + Dx * (Gap + Len), Y1 = Cy + Dy * (Gap + Len);
		DrawLine(X0 + 1.0f, Y0 + 1.0f, X1 + 1.0f, Y1 + 1.0f, Ts, Th);
		DrawLine(X0, Y0, X1, Y1, Tc, Th);
	}
}

void ABRWeaponHUD::DrawWeaponPanel(ABRWeaponCharacter* C)
{
	// W7 MELEE: while the katana is drawn the panel shows it (name, stamina, last cut) instead of the gun
	if (const UBRMeleeComponent* Mc = C->FindComponentByClass<UBRMeleeComponent>(); Mc && Mc->IsHudActive())
	{
		const float Wd = Canvas->SizeX, Hh = Canvas->SizeY;
		const float Mg = 44.0f * Sc, Xr = Wd - Mg, Yb = Hh - Mg;
		TextR(TEXT("KATANA"), Xr, Yb - 128.0f * Sc, 15.0f, FLinearColor(1.0f, 1.0f, 1.0f, 0.95f), 2, TEXT("Bold"), 140);
		const float St = FMath::Clamp(Mc->GetStamina(), 0.0f, 1.0f);
		const float Bw = 150.0f * Sc, Bh = 5.0f * Sc, X0 = Xr - Bw, Y0 = Yb - 60.0f * Sc;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.35f), X0 - 1.0f, Y0 - 1.0f, Bw + 2.0f, Bh + 2.0f);
		DrawRect((St < 0.3f ? FLinearColor(1.0f, 0.55f, 0.3f, 0.9f) : FLinearColor(0.85f, 0.92f, 0.95f, 0.85f)), X0, Y0, Bw * St, Bh);
		TextR(TEXT("STAMINA"), Xr, Y0 - 16.0f * Sc, 11.0f, FLinearColor(0.75f, 0.78f, 0.8f, 0.8f), 2, TEXT("Regular"), 40);
		const FString Last = Mc->GetHudLine();
		if (!Last.IsEmpty())
		{
			TextR(Last, Xr, Yb - 36.0f * Sc, 13.0f, FLinearColor(0.95f, 0.95f, 0.92f, 0.9f), 2, TEXT("Regular"), 40);
		}
		TextR(TEXT("LMB slash   F thrust   RMB guard   5 sheathe"), Xr, Yb - 14.0f * Sc, 10.5f, FLinearColor(0.75f, 0.78f, 0.8f, 0.7f), 2, TEXT("Regular"), 40);
		return;
	}
	const FBRGunDef* G = C->GetGun();
	FBallisticGunInfo Info;
	if (!G || !UBallisticsSubsystem::FindGun(G->Id, Info))
	{
		return;
	}
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const float M = 44.0f * Sc;
	const float X1 = W - M;
	const float YBase = H - M;
	// W6: rounds = magazine + the chambered one ("30 + 1"); pips = the magazine, one extra pip apart for the chamber
	const int32 Total = C->GetRounds(), MagRounds = C->GetMagRounds(), Cap = FMath::Max(1, C->GetMagCapacity());
	const bool bChamber = C->IsChambered();
	// gun selected: the name block is brighter for a moment
	const float Fresh = 1.0f - FMath::SmoothStep(1.2f, 2.2f, C->GetGunAge());
	const float Ads = C->GetAds();
	const float PanelA = 1.0f - 0.35f * FMath::SmoothStep(0.5f, 1.0f, Ads);   // recedes while aiming
	const FLinearColor AmmoCol = Total == 0 ? GRed : (MagRounds * 4 <= Cap ? FLinearColor(1.0f, 0.78f, 0.45f, 1.0f) : GWhite);
	const float CapW = TextR(FString::Printf(TEXT("/ %d"), Cap), X1, YBase - 26.0f * Sc, 17.0f, GDim * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Regular"));
	const float PlusW = TextR(bChamber ? TEXT("+1") : TEXT("+0"), X1 - CapW - 8.0f * Sc, YBase - 26.0f * Sc, 17.0f, (bChamber ? GGold : GRed) * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Bold"));
	TextR(FString::FromInt(MagRounds), X1 - CapW - PlusW - 16.0f * Sc, YBase - 50.0f * Sc, 44.0f, AmmoCol * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Light"), 0, 0.5f);
	// magazine pips (one per round up to 30) + the chamber pip
	const float PipY = YBase - 62.0f * Sc;
	if (Cap <= 30)
	{
		const float Pw = (Cap > 10 ? 3.0f : 5.0f) * Sc, Ph = (Cap > 10 ? 7.0f : 9.0f) * Sc, Gp = (Cap > 10 ? 2.0f : 3.0f) * Sc;
		float X = X1 - Pw;
		DrawRect(bChamber ? GGold * FLinearColor(1, 1, 1, 0.9f * PanelA) : FLinearColor(1.0f, 1.0f, 1.0f, 0.16f * PanelA), X, PipY - 3.0f * Sc, Pw, Ph + 3.0f * Sc);
		X -= Pw + Gp * 3.0f;
		for (int32 I = Cap - 1; I >= 0; --I)
		{
			const bool bFull = I < MagRounds;
			DrawRect(bFull ? FLinearColor(0.95f, 0.95f, 0.92f, 0.85f * PanelA) : FLinearColor(1.0f, 1.0f, 1.0f, 0.16f * PanelA), X, PipY, Pw, Ph);
			X -= Pw + Gp;
		}
	}
	// gun name, optic, ammunition + fire mode
	const FString Name = Upper(Info.ShortName.IsEmpty() ? G->Id.ToString() : Info.ShortName);
	TextR(Name, X1, YBase - 128.0f * Sc, 15.0f, FLinearColor(1.0f, 1.0f, 1.0f, (0.82f + 0.18f * Fresh) * PanelA), 2, TEXT("Bold"), 140);
	const FBROpticDef& Op = C->GetOptic();
	if (Op.Kind == EBROpticKind::Scope)
	{
		FString O = Op.Name;
		O.ReplaceInline(TEXT("×"), TEXT("x"));
		TextR(FString::Printf(TEXT("%s   %.1fx"), *O, C->GetScopeMag()), X1, YBase - 108.0f * Sc, 12.5f, GDim * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Regular"), 40);
	}
	else
	{
		TextR(Upper(Op.Name), X1, YBase - 108.0f * Sc, 12.5f, GDim * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Regular"), 80);
	}
	const FBRAmmoDef* Am = BRAmmo::Find(C->GetAmmoId());
	const FBRGunData* Gd = BRGunData::Find(G->Id);
	FString Mode = Gd ? Gd->FireModes : FString();
	Mode = Mode.Left(Mode.Find(TEXT(" ("))>0 ? Mode.Find(TEXT(" (")) : Mode.Len()).ToUpper();
	TextR(FString::Printf(TEXT("%s   %s"), Am ? *Am->ShortName : TEXT("-"), *Mode), X1, YBase - 88.0f * Sc, 12.5f, GDim * FLinearColor(1, 1, 1, PanelA), 2, TEXT("Regular"), 40);
	// reload progress under the count
	if (C->Viewmodel && C->Viewmodel->IsReloading())
	{
		const float K = FMath::Clamp(C->Viewmodel->GetReloadTime() / FMath::Max(0.1f, C->Viewmodel->GetReloadLength()), 0.0f, 1.0f);
		const float Bw = 150.0f * Sc;
		DrawRect(FLinearColor(1.0f, 1.0f, 1.0f, 0.15f), X1 - Bw, YBase + 6.0f * Sc, Bw, 2.0f * Sc);
		DrawRect(GGold, X1 - Bw, YBase + 6.0f * Sc, Bw * K, 2.0f * Sc);
		TextR(TEXT("RELOADING"), X1 - Bw, YBase + 12.0f * Sc, 11.0f, GGold, 0, TEXT("Bold"), 160);
	}
	else if (Total == 0)
	{
		TextR(TEXT("RELOAD  [R]"), X1, YBase + 2.0f * Sc, 11.0f, GRed, 2, TEXT("Bold"), 160);
	}
}

void ABRWeaponHUD::DrawDopePanel(ABRWeaponCharacter* C)
{
	const bool bFit = CVarHudFit.GetValueOnGameThread() != 0;
	if (bFit)
	{
		// W12 SWEEP: the holstered gun's ballistic dope (ELEV / WIND / DROP) stayed on screen while the katana was drawn
		if (const UBRMeleeComponent* Mc = C->FindComponentByClass<UBRMeleeComponent>(); Mc && Mc->IsHudActive())
		{
			return;
		}
	}
	const FBRGunDef* G = C->GetGun();
	FBallisticGunInfo Info;
	UBRShotSubsystem* S = C->GetShots();
	if (!G || !S || !UBallisticsSubsystem::FindGun(G->Id, Info))
	{
		return;
	}
	const float H = Canvas->SizeY;
	const float M = 44.0f * Sc;
	const float Ads = C->GetAds();
	const float A = 1.0f - 0.3f * FMath::SmoothStep(0.5f, 1.0f, Ads);
	const float Pw = 232.0f * Sc, Ph = 128.0f * Sc;
	const float X0 = M, Y0 = H - M - Ph;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.22f * A), X0, Y0, Pw, Ph);
	DrawRect(FLinearColor(1.0f, 1.0f, 1.0f, 0.55f * A), X0, Y0, 2.0f * Sc, Ph);
	const float Lx = X0 + 14.0f * Sc, Vx = X0 + 120.0f * Sc;
	const FLinearColor Lab = GDim * FLinearColor(1, 1, 1, A), Val = GWhite * FLinearColor(1, 1, 1, A);
	const FName Ammo = C->GetAmmoId();
	const FBRAmmoDef* Am = BRAmmo::Find(Ammo);
	const int32 ZeroM = C->GetZeroM();
	if (C->IsMagOptic())
	{
		TextR(TEXT("ELEV"), Lx, Y0 + 13.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 160);
		TextR(FString::Printf(TEXT("%+.1f"), C->GetTurretElevMrad()), Vx, Y0 + 6.0f * Sc, 21.0f, Val, 2, TEXT("Regular"));
		TextR(TEXT("MIL"), Vx + 5.0f * Sc, Y0 + 13.0f * Sc, 11.0f, Lab, 0, TEXT("Regular"), 60);
		TextR(TEXT("WIND"), Lx, Y0 + 40.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 160);
		TextR(FString::Printf(TEXT("%+.1f"), C->GetTurretWindMrad()), Vx, Y0 + 33.0f * Sc, 21.0f, Val, 2, TEXT("Regular"));
		TextR(TEXT("MIL"), Vx + 5.0f * Sc, Y0 + 40.0f * Sc, 11.0f, Lab, 0, TEXT("Regular"), 60);
	}
	else
	{
		TextR(TEXT("HOLD"), Lx, Y0 + 13.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 160);
		TextR(TEXT("over / under"), Lx + 64.0f * Sc, Y0 + 11.0f * Sc, 13.0f, Val, 0, TEXT("Regular"));
		TextR(TEXT("MV"), Lx, Y0 + 40.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 160);
		TextR(FString::Printf(TEXT("%.0f m/s"), BRAmmo::MuzzleVelocity(G->Id, Ammo)), Lx + 64.0f * Sc, Y0 + 38.0f * Sc, 13.0f, Val, 0, TEXT("Regular"));
	}
	const FString ZeroTxt = FString::Printf(TEXT("ZERO %d m"), ZeroM);
	TextR(ZeroTxt, Lx, Y0 + 68.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 100);
	// wind gauge position (drawn below): its speed / CALM text shares this row
	const float Gx = X0 + Pw - 38.0f * Sc, Gy = Y0 + 34.0f * Sc, Gr = 20.0f * Sc;
	const FString AmmoName = Am ? Am->ShortName : TEXT("-");
	if (bFit)
	{
		// W12 SWEEP: "A-MAX 750 gr" ran into the wind speed ("4.0 m/s") on this row: start after the ZERO label, end before
		// the wind text, smaller type only when it still does not fit
		const FString WindTxt = S->Env.bWind ? FString::Printf(TEXT("%.1f m/s"), S->WindSpeedMs) : FString(TEXT("CALM"));
		const float WindL = Gx - 0.5f * MeasureR(WindTxt, 11.0f, S->Env.bWind ? TEXT("Regular") : TEXT("Bold"), S->Env.bWind ? 0 : 120) - 8.0f * Sc;
		const float Ax = FMath::Min(Lx + 96.0f * Sc, Lx + MeasureR(ZeroTxt, 11.0f, TEXT("Bold"), 100) * 1.1f + 8.0f * Sc);
		float Px = 12.0f;
		while (Px > 9.0f && Ax + MeasureR(AmmoName, Px) * 1.15f > WindL)
		{
			Px -= 0.5f;
		}
		TextR(AmmoName, Ax, Y0 + 67.0f * Sc + (12.0f - Px) * 0.5f * Sc, Px, Val, 0, TEXT("Regular"));
	}
	else
	{
		TextR(AmmoName, Lx + 96.0f * Sc, Y0 + 67.0f * Sc, 12.0f, Val, 0, TEXT("Regular"));
	}
	// drop table for this ammunition and zero (the dope the hold-over needs): mil below the line of sight at three ranges
	if (DopeKey != FString::Printf(TEXT("%s|%s|%d|%.3f"), *G->Id.ToString(), *Ammo.ToString(), ZeroM, C->GetSightHeightM()))
	{
		DopeKey = FString::Printf(TEXT("%s|%s|%d|%.3f"), *G->Id.ToString(), *Ammo.ToString(), ZeroM, C->GetSightHeightM());
		DopeRanges.Reset();
		DopeDrop.Reset();
		FBallisticProjectile Proj;
		if (BRAmmo::MakeProjectile(G->Id, Ammo, 15.0, Proj))
		{
			FBallisticEnvironment Ref;   // the zeroing atmosphere, calm
			Ref.TemperatureC = 15.0;
			Ref.PressureHpa = 1013.25;
			Ref.HumidityPct = 50.0;
			Ref.bWind = false;
			Ref.bCoriolis = false;
			Ref.bSpinDrift = false;
			Ref.bAeroJump = false;
			const bool bPistol = G->Id == FName("p17");
			const TArray<double> Ranges = bPistol ? TArray<double>{25.0, 50.0, 100.0} : TArray<double>{100.0, 200.0, 300.0};
			const TArray<FBallisticDopeRow> Rows = C->GetShots()->GetBallistics()->ProjectileDopeTable(Proj, Ref, Ranges, ZeroM, C->GetSightHeightM());
			for (int32 I = 0; I < Rows.Num(); ++I)
			{
				DopeRanges.Add(static_cast<int32>(Ranges[I]));
				DopeDrop.Add(static_cast<float>(Rows[I].DropMRAD));
			}
		}
	}
	TextR(TEXT("DROP"), Lx, Y0 + 92.0f * Sc, 11.0f, Lab, 0, TEXT("Bold"), 160);
	float Xd = Lx + 50.0f * Sc;
	if (bFit)
	{
		// W12 SWEEP: fixed 58 px columns ran the rifle rows together ("100m +0.0200m +0.7300m +1.0") and past the panel: measured
		// columns with a gap, smaller type only when the row still does not fit the panel
		TArray<FString> Cells;
		for (int32 I = 0; I < DopeRanges.Num(); ++I)
		{
			Cells.Add(FString::Printf(TEXT("%dm %+.1f"), DopeRanges[I], DopeDrop[I]));
		}
		// MeasureR reads the legacy font metrics, ~15 % under what Slate draws: fit on 1.15 x the estimate, advance by the
		// drawn width, never closer than the old 58 px columns
		const float Gap = 9.0f * Sc, Right = X0 + Pw - 4.0f * Sc, Col = 56.0f * Sc;
		float Px = 12.0f, Tot = 0.0f;
		for (;;)
		{
			Tot = 0.0f;
			for (const FString& Cs : Cells)
			{
				Tot += FMath::Max(Col * Px / 12.0f, MeasureR(Cs, Px) * 1.15f + Gap);
			}
			if (Px <= 9.0f || Xd + Tot - Gap <= Right)
			{
				break;
			}
			Px -= 0.5f;
		}
		for (const FString& Cs : Cells)
		{
			const float Drawn = TextR(Cs, Xd, Y0 + 91.0f * Sc + (12.0f - Px) * 0.5f * Sc, Px, Val, 0, TEXT("Regular"));
			Xd += FMath::Max(Col * Px / 12.0f, (Drawn > 0.0f ? Drawn : MeasureR(Cs, Px) * 1.15f) + Gap);
		}
	}
	else
	{
		for (int32 I = 0; I < DopeRanges.Num(); ++I)
		{
			TextR(FString::Printf(TEXT("%dm %+.1f"), DopeRanges[I], DopeDrop[I]), Xd, Y0 + 91.0f * Sc, 12.0f, Val, 0, TEXT("Regular"));
			Xd += 58.0f * Sc;
		}
	}
	TextR(TEXT("mil below the line of sight; + = hold over"), Lx, Y0 + 110.0f * Sc, 9.5f, Lab, 0, TEXT("Regular"));
	// wind gauge: arrow = where the wind blows, relative to the view (up = where you look); Gx / Gy / Gr above
	Circle(Gx, Gy, Gr, FLinearColor(1.0f, 1.0f, 1.0f, 0.28f * A), FMath::Max(1.0f, Sc), 40);
	DrawRect(FLinearColor(1.0f, 1.0f, 1.0f, 0.5f * A), Gx - 1.0f, Gy - Gr - 3.0f * Sc, 2.0f, 5.0f * Sc);   // "12 o'clock" tick
	if (S->Env.bWind)
	{
		const float ViewYaw = C->GetAimForward().Rotation().Yaw;   // range axis = +X (yaw 0)
		const float To = FMath::DegreesToRadians(S->WindFromDeg + 180.0f - ViewYaw);
		const FVector2D D(FMath::Sin(To), -FMath::Cos(To));
		const FVector2D T0 = FVector2D(Gx, Gy) - D * Gr * 0.7f, T1 = FVector2D(Gx, Gy) + D * Gr * 0.7f;
		const FVector2D Nn(-D.Y, D.X);
		const FLinearColor Ac(0.55f, 0.85f, 1.0f, 0.95f * A);
		const float Th = FMath::Max(1.5f, 2.0f * Sc);
		DrawLine(T0.X, T0.Y, T1.X, T1.Y, Ac, Th);
		const FVector2D H1 = T1 - D * 7.0f * Sc + Nn * 5.0f * Sc, H2 = T1 - D * 7.0f * Sc - Nn * 5.0f * Sc;
		DrawLine(T1.X, T1.Y, H1.X, H1.Y, Ac, Th);
		DrawLine(T1.X, T1.Y, H2.X, H2.Y, Ac, Th);
		TextR(FString::Printf(TEXT("%.1f m/s"), S->WindSpeedMs), Gx, Y0 + 66.0f * Sc, 11.0f, Val, 1, TEXT("Regular"));
	}
	else
	{
		TextR(TEXT("CALM"), Gx, Y0 + 66.0f * Sc, 11.0f, Lab, 1, TEXT("Bold"), 120);
	}
}

// W6: red dot. The reticle is collimated: the dot is where the bore points, so it sits on the aim point (screen centre at full ADS)
// whatever the head does. Core + soft glow, brighter than the scene, only when the sight is up.
void ABRWeaponHUD::DrawRedDot(ABRWeaponCharacter* C)
{
	const float Ads = C->GetAds();
	const float A = FMath::SmoothStep(0.55f, 0.95f, Ads);
	if (A <= 0.01f)
	{
		return;
	}
	const FBROpticDef& Op = C->GetOptic();
	const float Cx = Canvas->SizeX * 0.5f, Cy = Canvas->SizeY * 0.5f;
	// 2 MOA = 0.58 mrad is sub-pixel at this FOV; real dots bloom to a few pixels on the eye
	const float PxPerMrad = Canvas->SizeY / (2.0f * FMath::Tan(FMath::DegreesToRadians(C->GetCurrentVFov()) * 0.5f) * 1000.0f);
	const float Core = FMath::Max(7.0f * Sc, Op.DotMoa * 0.2909f * PxPerMrad);
	for (int32 I = 4; I >= 1; --I)
	{
		const float R = Core * (0.5f + I * 0.9f);
		DrawRect(FLinearColor(1.0f, 0.05f, 0.03f, 0.10f * A * (5 - I) * 0.5f), Cx - R, Cy - R, 2.0f * R, 2.0f * R);
	}
	DrawRect(FLinearColor(1.0f, 0.12f, 0.08f, 0.95f * A), Cx - Core * 0.5f, Cy - Core * 0.5f, Core, Core);
}

void ABRWeaponHUD::DrawShotLine(ABRWeaponCharacter* C)
{
	UBRShotSubsystem* S = C->GetShots();
	if (!S)
	{
		return;
	}
	const FBRShotCard& K = S->GetLastCard();
	const double Now = GetWorld()->GetTimeSeconds();
	if (K.N != CardN)
	{
		CardN = K.N;
		CardT = Now;
	}
	const float Age = static_cast<float>(Now - CardT);
	if (K.N <= 0 || Age > 5.0f)
	{
		return;
	}
	const float A = FMath::SmoothStep(0.0f, 0.12f, Age) * (1.0f - FMath::SmoothStep(3.5f, 5.0f, Age));
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	// below the lens / sights, above the panels
	const float Y = H - 86.0f * Sc;
	FString Head, Body;
	if (K.bHitTarget)
	{
		Head = TEXT("HIT");
		FString Lbl = K.Result;
		int32 P = Lbl.Find(TEXT("HIT "));
		Lbl = P >= 0 ? Lbl.Mid(P + 4) : Lbl;
		P = Lbl.Find(TEXT(" ("));
		if (P >= 0)
		{
			Lbl = Lbl.Left(P);
		}
		Body = FString::Printf(TEXT("%s     %.1f cm %s  %.1f cm %s     %.0f m   %.2f s   Mach %.2f"), *Upper(Lbl), FMath::Abs(K.HitUCm), K.HitUCm >= 0 ? TEXT("R") : TEXT("L"),
		                       FMath::Abs(K.HitVCm), K.HitVCm >= 0 ? TEXT("HIGH") : TEXT("LOW"), K.RangeM, K.TofS, K.Mach);
	}
	else if (K.Result.StartsWith(TEXT("HIT - ")))
	{
		// LEAD wave 8: a person hit ("HIT - person, right thigh at 9 m | through ... | stopped by ...")
		Head = TEXT("HIT");
		FString R = K.Result.Mid(6);
		int32 P = R.Find(TEXT(" | "));
		if (P >= 0)
		{
			R = R.Left(P);
		}
		Body = FString::Printf(TEXT("%s     %.2f s"), *Upper(R), K.TofS);
	}
	else
	{
		Head = TEXT("MISS");
		FString R = K.Result;
		R.RemoveFromStart(TEXT("MISS - "));
		R.ReplaceInline(TEXT("impact at "), TEXT(""));
		Body = FString::Printf(TEXT("%s     %.2f s"), *R, K.TofS);
	}
	float Px = 14.0f;
	if (CVarHudFit.GetValueOnGameThread() != 0)
	{
		// W12 SWEEP: a miss / pass-through line ran across the whole screen, over both corner panels, and spelled out internal
		// object names ("through 2 objects: Actor1/SM_Tameshi_Tatami (...), timber_backstop2_41_timber_backstop/... | stopped by
		// BRTerrainPatch_0 (soil)"). Keep the impact part, say what stopped it by material, and fit the gap between the panels.
		FString Tail;
		TArray<FString> Parts;
		Body.ParseIntoArray(Parts, TEXT(" | "), true);
		if (Parts.Num() > 1)
		{
			FString Last = Parts.Last();
			FString Tof;
			if (Last.Split(TEXT("     "), &Last, &Tof, ESearchCase::CaseSensitive, ESearchDir::FromEnd))
			{
				Tail = TEXT("     ") + Tof;   // "     0.05 s"
			}
			FString Mid;
			for (int32 I = 1; I < Parts.Num(); ++I)
			{
				FString P = I == Parts.Num() - 1 ? Last : Parts[I];
				if (P.StartsWith(TEXT("through ")))
				{
					int32 C = INDEX_NONE;
					if (P.FindChar(TEXT(':'), C))
					{
						P = P.Left(C);   // "through 2 objects"
					}
				}
				else if (P.StartsWith(TEXT("stopped by ")))
				{
					const int32 Op = P.Find(TEXT("("), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
					const int32 Cp = P.Find(TEXT(")"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
					P = Op != INDEX_NONE && Cp > Op ? TEXT("stopped in ") + P.Mid(Op + 1, Cp - Op - 1) : FString(TEXT("stopped"));
				}
				else
				{
					continue;
				}
				Mid += TEXT("  |  ") + P;
			}
			Body = Parts[0] + Mid + Tail;
		}
		const float Avail = W - 2.0f * (44.0f + 232.0f + 20.0f) * Sc - 28.0f * Sc;
		auto Width = [&](float P) { return 1.15f * (MeasureR(Head, P, TEXT("Bold"), 220) + MeasureR(Body, P, TEXT("Regular"), 20)) + 18.0f * Sc; };   // MeasureR reads ~15 % short
		while (Px > 11.0f && Width(Px) > Avail)
		{
			Px -= 0.5f;
		}
		if (Width(Px) > Avail && Parts.Num() > 1)
		{
			Body = Parts[0] + Tail;   // the impact part alone
		}
		while (Width(Px) > Avail && Body.Len() > 8)
		{
			Body = Body.LeftChop(4).TrimEnd() + TEXT("...");   // last resort: cut the end
		}
	}
	const float Hw = MeasureR(Head, Px, TEXT("Bold"), 220);
	const float Bw = MeasureR(Body, Px, TEXT("Regular"), 20);
	const float Tot = Hw + 18.0f * Sc + Bw;
	const float X0 = W * 0.5f - Tot * 0.5f;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.25f * A), X0 - 14.0f * Sc, Y - 6.0f * Sc, Tot + 28.0f * Sc, 30.0f * Sc);
	TextR(Head, X0, Y + (14.0f - Px) * 0.5f * Sc, Px, (K.bHitTarget ? GGold : FLinearColor(0.9f, 0.9f, 0.88f, 1.0f)) * FLinearColor(1, 1, 1, A), 0, TEXT("Bold"), 220);
	TextR(Body, X0 + Hw + 18.0f * Sc, Y + (14.0f - Px) * 0.5f * Sc, Px, FLinearColor(0.92f, 0.93f, 0.9f, 0.9f * A), 0, TEXT("Regular"), 20);
}

void ABRWeaponHUD::DrawBreath(ABRWeaponCharacter* C)
{
	const float Ads = C->GetAds();
	const float Fr = C->GetBreathFrac();
	const bool bOut = C->IsOutOfBreath();
	const float A = FMath::SmoothStep(0.6f, 0.95f, Ads) * ((C->IsHoldingBreath() || bOut || Fr < 0.999f) ? 1.0f : 0.0f);
	if (A <= 0.01f)
	{
		return;
	}
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	const float Bw = 140.0f * Sc, Bh = FMath::Max(2.0f, 3.0f * Sc);
	const float X0 = W * 0.5f - Bw * 0.5f, Y0 = H * 0.82f;
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.3f * A), X0 - 1.0f, Y0 - 1.0f, Bw + 2.0f, Bh + 2.0f);
	const FLinearColor Col = bOut ? GRed : (Fr < 0.35f ? FLinearColor(1.0f, 0.7f, 0.4f, 1.0f) : FLinearColor(0.85f, 0.92f, 0.95f, 1.0f));
	DrawRect(Col * FLinearColor(1, 1, 1, 0.85f * A), X0, Y0, Bw * (bOut ? 1.0f : Fr), Bh);
	TextR(bOut ? TEXT("OUT OF BREATH") : TEXT("HOLD BREATH"), W * 0.5f, Y0 + 8.0f * Sc, 10.0f, FLinearColor(1.0f, 1.0f, 1.0f, 0.6f * A), 1, TEXT("Bold"), 200);
}

void ABRWeaponHUD::DrawDebug(ABRWeaponCharacter* C)
{
	const float H = Canvas->SizeY;
	const FLinearColor White(0.95f, 0.95f, 0.92f, 1.0f), Dim(0.75f, 0.78f, 0.8f, 1.0f), Amber(1.0f, 0.78f, 0.3f, 1.0f);
	DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.35f), 0.0f, 0.0f, Canvas->SizeX, 70.0f);
	float Y = 14.0f;
	const FBRGunDef* G = C->GetGun();
	FBallisticGunInfo Info;
	if (G && UBallisticsSubsystem::FindGun(G->Id, Info))
	{
		Text(FString::Printf(TEXT("%s   [%d / %d]%s"), *G->DisplayName, C->GetRounds(), C->GetMagCapacity(), C->IsRested() ? TEXT("   RESTED (bench)") : TEXT("")), 16.0f, Y, White, 1.15f);
		Y += 20.0f;
		FString L2 = FString::Printf(TEXT("%s %s, MV %.0f m/s, zero %.0f m"), *Info.CaliberId.ToString(), *Info.Mechanism.ToString(), Info.MuzzleVelocityMs, Info.ZeroRangeM);
		if (Info.bHasOptic)
		{
			L2 += FString::Printf(TEXT("   |   %s %.1fx   elev %+.1f  wind %+.1f mrad"), *Info.Optic.Name, C->GetScopeMag(), C->GetTurretElevMrad(), C->GetTurretWindMrad());
		}
		if (C->IsHoldingBreath())
		{
			L2 += TEXT("   |   holding breath");
		}
		Text(L2 + FString::Printf(TEXT("   |   focus %.1f m"), C->GetFocusCm() / 100.0f), 16.0f, Y, Dim);
		Y += 18.0f;
	}
	if (UBRShotSubsystem* S = C->GetShots())
	{
		Text(FString::Printf(TEXT("wind %s %.1f m/s from %.0f deg, gust %.2f   |   %.0f C  %.1f hPa  %.0f %%   |   dispersion %s   |   in flight %d"),
		                     S->Env.bWind ? TEXT("ON") : TEXT("OFF"), S->WindSpeedMs, S->WindFromDeg, S->Gust, S->Env.TemperatureC,
		                     S->Env.PressureHpa, S->Env.HumidityPct, S->bDispersion ? TEXT("ON") : TEXT("OFF"), S->GetBulletsInFlight()),
		     16.0f, Y, Dim);
		const FBRShotCard& K = S->GetLastCard();
		if (K.N > 0)
		{
			DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.35f), 0.0f, H - 140.0f, Canvas->SizeX, 140.0f);
			float Yc = H - 128.0f;
			Text(FString::Printf(TEXT("SHOT #%d  %s  -  %s"), K.N, *K.Gun, *K.Result), 16.0f, Yc, K.bHitTarget ? Amber : White, 1.15f);
			Yc += 21.0f;
			Text(FString::Printf(TEXT("range %.1f m    time of flight %.3f s    drop below bore %.1f cm    impact vs. line of sight %+.2f mrad up, %+.2f mrad right"),
			                     K.RangeM, K.TofS, K.DropBoreM * 100.0f, K.VertMrad, K.HorizMrad), 16.0f, Yc, White);
			Yc += 18.0f;
			Text(FString::Printf(TEXT("MV %.0f m/s -> impact %.0f m/s (Mach %.2f), %.0f J    sound back after %.2f s    Sg %.2f    solver %.1f ms"),
			                     K.MvMs, K.ImpactVelMs, K.Mach, K.EnergyJ, K.SoundDelayS, K.StabilitySg, K.SimMs), 16.0f, Yc, Dim);
		}
	}
	Text(TEXT("WASD move  Shift sprint / hold breath (ADS)  Ctrl crouch  Space jump  LMB fire  RMB aim  1-4 / wheel gun  wheel or +/- zoom  arrows turrets  Z zero  R reload  H paste  T trace  G wind  N dispersion  V scope mode  I reticle illum  J arms  F1 this page"),
	     16.0f, H - 22.0f, FLinearColor(0.85f, 0.85f, 0.85f, 0.9f), 0.9f);
}

void ABRWeaponHUD::DrawHUD()
{
	Super::DrawHUD();
	ABRWeaponCharacter* C = Cast<ABRWeaponCharacter>(GetOwningPawn());
	if (!C || !Canvas)
	{
		return;
	}
	if (!Roboto)
	{
		Roboto = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	const float W = Canvas->SizeX, H = Canvas->SizeY;
	Sc = FMath::Max(0.5f, H / 1080.0f);
	if (C->IsScopeView())
	{
		DrawScope(C);
	}
	else if (C->IsScopeLens())
	{
		DrawLens(C);
	}
	DrawCrosshair(C);
	if (C->IsRedDot())
	{
		DrawRedDot(C);
	}
	if (C->IsDebugHud())
	{
		DrawDebug(C);
		return;
	}
	DrawWeaponPanel(C);
	DrawDopePanel(C);
	DrawShotLine(C);
	DrawBreath(C);
	// transient message (gun switched, turrets zeroed, ...)
	float Age = 0.0f;
	const FString M = C->GetMessage(Age);
	if (!M.IsEmpty() && Age < 3.0f)
	{
		const float A = FMath::Clamp(3.0f - Age, 0.0f, 1.0f) * FMath::SmoothStep(0.0f, 0.1f, Age);
		TextR(M, W * 0.5f, H * 0.14f, 16.0f, FLinearColor(1.0f, 1.0f, 1.0f, 0.9f * A), 1, TEXT("Regular"), 40);
	}
	// RENDER2's time-of-day label lives in the corner slot (their own bottom-right label is switched off)
	if (ABRTimeOfDay* Tod = ABRTimeOfDay::Get(this))
	{
		Tod->SetDrawLabel(false);
		CornerLabel = Tod->GetLabelText().ToUpper();
	}
	if (!CornerLabel.IsEmpty())
	{
		TextR(CornerLabel, W - 44.0f * Sc, 36.0f * Sc, 13.0f, FLinearColor(1.0f, 1.0f, 1.0f, 0.72f), 2, TEXT("Bold"), 140);
	}
}
