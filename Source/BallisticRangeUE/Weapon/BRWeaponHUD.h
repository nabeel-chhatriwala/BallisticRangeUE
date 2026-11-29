// BRWeaponHUD.h — canvas HUD for the weapons (weapons agent).
// Round 3: a restrained modern HUD instead of raw debug text (Roboto via Slate font info on the canvas, scaled to the
// screen height):
//   bottom right : gun name, optic + magnification, magazine pips, big round count (+ reload progress)
//   bottom left  : dope panel — turret ELEV / WIND (mil), zero, wind gauge (arrow relative to the view)
//   centre       : hip crosshair (dot + spread ticks, only at the hip without an optic view), breath meter at ADS,
//                  one discreet hit-info line after each shot that fades out
//   top right    : CornerLabel slot (time-of-day label etc. — other systems call SetCornerLabel)
//   F1           : the old full debug text (gun / environment / last shot card / controls)
// The scope: through-the-lens image (M_BR_ScopeLens: sharpened, tone-corrected capture, FFP reticles, edge CA, glare,
// eyebox shadow, black eyepiece housing) or the round-1 full-screen view (V).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "BRWeaponHUD.generated.h"

class UMaterialInstanceDynamic;
class UFont;

UCLASS()
class BALLISTICRANGEUE_API ABRWeaponHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void DrawHUD() override;

	/** Small label in the top-right corner (e.g. the time of day). Empty = hidden. */
	UFUNCTION(BlueprintCallable, Category = "HUD")
	void SetCornerLabel(const FString& Label) { CornerLabel = Label; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "HUD") FString CornerLabel;

private:
	void DrawScope(class ABRWeaponCharacter* C);
	void DrawLens(class ABRWeaponCharacter* C);
	void DrawCrosshair(class ABRWeaponCharacter* C);
	void DrawWeaponPanel(class ABRWeaponCharacter* C);
	void DrawDopePanel(class ABRWeaponCharacter* C);
	void DrawRedDot(class ABRWeaponCharacter* C);
	void DrawShotLine(class ABRWeaponCharacter* C);
	void DrawBreath(class ABRWeaponCharacter* C);
	void DrawDebug(class ABRWeaponCharacter* C);
	/** Legacy small-font text (F1 debug page). */
	void Text(const FString& S, float X, float Y, const FLinearColor& Col, float Scale = 1.0f, bool bShadow = true);
	/** Roboto text: Px = cap-to-descender pixel size at 1080p (scaled), Align 0 left / 1 centre / 2 right. Returns the width. */
	float TextR(const FString& S, float X, float Y, float Px, const FLinearColor& Col, int32 Align = 0, const TCHAR* Face = TEXT("Regular"),
	            int32 Spacing = 0, float ShadowA = 0.55f);
	float MeasureR(const FString& S, float Px, const TCHAR* Face = TEXT("Regular"), int32 Spacing = 0) const;
	void Circle(float Cx, float Cy, float R, const FLinearColor& Col, float Thick, int32 Seg = 32);

	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> MaskMid;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> LensMid;
	UPROPERTY(Transient) TObjectPtr<UFont> Roboto;
	float Sc = 1.0f;          // screen height / 1080
	int32 CardN = 0;
	double CardT = -100.0;
	FString LastMsg;
	// W6: cached drop table of the dope panel (gun | ammo | zero | sight)
	FString DopeKey;
	TArray<int32> DopeRanges;
	TArray<float> DopeDrop;
};
