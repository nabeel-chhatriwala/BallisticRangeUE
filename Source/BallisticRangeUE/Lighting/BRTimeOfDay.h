// BRTimeOfDay.h -- runtime time of day + weather (RENDER2 agent, lighting / atmosphere / post owner).
//
// ABRTimeOfDay drives the Range_Terrain lighting actors (found by component class, so it works in -game where actor
// labels may not exist): directional sun (rotation from the Godot solar model lat 45 / decl 18, lux, colour, shafts),
// sky light, sky atmosphere (sky luminance factor, Mie haze, aerial perspective), exponential height fog (+ ground mist
// layer, volumetric fog), volumetric clouds (coverage / density via a dynamic material instance), the unbound post
// process volume (exposure range + bias, grade, bloom, local exposure) and warm practical lights tagged "BR_Practical".
//
// Presets mirror the Godot game (ui/ui_style.gd TIME_OF_DAY + range_lighting.gd SKIES): Dawn 6.9, Morning 8.5,
// Noon 12.5, Afternoon 16.0, Golden hour 19.0 (default), Sunset 19.5, Overcast (12.5, no sun).
// Keys: ',' previous preset, '.' next preset (both free in Weapon/**). Console: br.tod <index|name|hours>, br.tod.label 0/1.
// A transient instance is auto-spawned in game worlds by UBRLightingSubsystem when the level has none (a placed one wins).
// HUD: draws a small "Golden hour 19:00" label bottom-right through AHUD::OnHUDPostRender (no Weapon/** edit needed);
// a HUD that wants to draw it itself: ABRTimeOfDay::Get(World)->GetLabelText() and SetDrawLabel(false).
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "BRTimeOfDay.generated.h"

class UDirectionalLightComponent;
class USkyLightComponent;
class USkyAtmosphereComponent;
class UExponentialHeightFogComponent;
class UVolumetricCloudComponent;
class APostProcessVolume;
class UMaterialInstanceDynamic;
class ULocalLightComponent;
class AHUD;
class UCanvas;

DECLARE_MULTICAST_DELEGATE_OneParam(FBRTimeOfDayChanged, class ABRTimeOfDay* /*TimeOfDay*/);

/** One time-of-day / weather state. All values absolute; transitions lerp field by field. */
USTRUCT(BlueprintType)
struct FBRTodPreset
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ToD") FString Name = TEXT("Golden hour");
	/** local solar time (h) for the sun direction (Godot RangeWorld.solar_position) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ToD") float Hours = 19.0f;
	/** 1 = overcast: no direct sun, flat sky light */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ToD") float Overcast = 0.0f;

	// ---- sun (DirectionalLight with "atmosphere sun light": the atmosphere transmittance colours it further)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunLux = 100000.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") FLinearColor SunColor = FLinearColor(1.0f, 0.644f, 0.402f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunVolumetricScattering = 2.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunShaftBloomScale = 0.2f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunShaftBloomThreshold = 3.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunDiskScale = 1.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sun") float SunSourceAngle = 0.5357f;

	// ---- sky light + atmosphere
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") float SkyLightIntensity = 3.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") FLinearColor SkyLightColor = FLinearColor(0.753f, 0.831f, 1.0f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") FLinearColor SkyLuminanceFactor = FLinearColor(1.4f, 1.95f, 3.3f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") float MieScatteringScale = 0.004f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") float MieAnisotropy = 0.8f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sky") float AerialPerspectiveScale = 1.3f;

	// ---- height fog / ground mist / volumetric fog
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float FogDensity = 0.0003f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float FogHeightFalloff = 0.25f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float MistDensity = 0.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float MistHeightFalloff = 0.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float VolFogScatteringDistribution = 0.75f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") float VolFogExtinctionScale = 3.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Fog") FLinearColor VolFogAlbedo = FLinearColor::White;

	// ---- clouds (scalar parameters of the cloud material, see ABRTimeOfDay::CloudCoverageParam / CloudDensityParam)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Clouds") float CloudCoverage = -0.2f;   // engine m_SimpleVolumetricCloud_Inst default; <= -50: leave
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Clouds") float CloudDensity = 0.008f;   // <= -50: leave
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Clouds") float CloudSkyOcclusion = 0.5f;

	// ---- post (unbound PostProcessVolume)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float ExposureBias = -1.1f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float ExposureMinEV100 = 10.2f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float ExposureMaxEV100 = 13.5f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float WhiteTemp = 6500.0f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float Saturation = 1.08f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float Contrast = 1.05f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") FLinearColor GainShadows = FLinearColor(0.97f, 1.0f, 1.04f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") FLinearColor GainHighlights = FLinearColor(1.03f, 1.0f, 0.97f);
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float BloomIntensity = 0.35f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float LocalExposureHighlights = 0.9f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Post") float LocalExposureShadows = 0.5f;

	// ---- practical lights (tag BR_Practical): multiplier of their placed intensity
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Practicals") float Practicals = 0.0f;
};

UCLASS(Blueprintable)
class BALLISTICRANGEUE_API ABRTimeOfDay : public AActor
{
	GENERATED_BODY()

public:
	ABRTimeOfDay();

	/** The active instance of World (placed one preferred), or nullptr. */
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay", meta = (WorldContext = "WorldContext"))
	static ABRTimeOfDay* Get(const UObject* WorldContext);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") TArray<FBRTodPreset> Presets;
	/** preset applied at BeginPlay (default: Golden hour, the shipped look) */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") int32 StartPreset = 4;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") float TransitionSeconds = 1.25f;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") bool bDrawLabel = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") bool bBindKeys = true;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") FName CloudCoverageParam = TEXT("Cloud_GlobalCoverage");
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "BR|TimeOfDay") FName CloudDensityParam = TEXT("Cloud_GlobalDensity");
	/** set by UBRLightingSubsystem on its transient fallback instance */
	UPROPERTY(Transient) bool bAutoSpawned = false;

	/** Switch to preset Index (wraps). bInstant = no transition (stills / first bind). Works in editor worlds too. */
	UFUNCTION(BlueprintCallable, CallInEditor, Category = "BR|TimeOfDay")
	void SetPreset(int32 Index, bool bInstant = false);
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay") void StepPreset(int32 Delta);
	/** Applies an arbitrary preset immediately (look-dev from Python). */
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay") void ApplyPresetValues(const FBRTodPreset& P);
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay") int32 FindPreset(const FString& NameOrHours) const;
	UFUNCTION(BlueprintPure, Category = "BR|TimeOfDay") int32 GetPresetIndex() const { return Current; }
	UFUNCTION(BlueprintPure, Category = "BR|TimeOfDay") FString GetLabelText() const;
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay") void SetDrawLabel(bool bDraw) { bDrawLabel = bDraw; }
	/** Godot solar model: unit vector TOWARDS the sun in UE axes for local solar time Hours. */
	UFUNCTION(BlueprintPure, Category = "BR|TimeOfDay") static FVector SunDirection(float Hours);
	UFUNCTION(BlueprintPure, Category = "BR|TimeOfDay") static FRotator SunRotation(float Hours);
	/** Finds (or re-finds) the lighting actors. Returns true if at least the sun was found. */
	UFUNCTION(BlueprintCallable, Category = "BR|TimeOfDay") bool BindTargets();

	/** fired after every applied change (also during transitions, at most once per frame) */
	FBRTimeOfDayChanged OnChanged;

	UFUNCTION(BlueprintPure, Category = "BR|TimeOfDay") static TArray<FBRTodPreset> DefaultPresets();
	/** look-dev (editor world, Python): also drive the cloud material through a dynamic instance */
	UPROPERTY(EditAnywhere, Transient, BlueprintReadWrite, Category = "BR|TimeOfDay") bool bLookDev = false;

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void Tick(float Dt) override;
	virtual bool ShouldTickIfViewportsOnly() const override { return false; }

private:
	void Apply(const FBRTodPreset& P);
	void DrawLabel(AHUD* Hud, UCanvas* Canvas);
	void TryBindInput();
	void TickAutotest(float Dt);
	void StepPrevKey() { StepPreset(-1); }
	void StepNextKey() { StepPreset(1); }

	TWeakObjectPtr<UDirectionalLightComponent> Sun;
	TWeakObjectPtr<USkyLightComponent> SkyLight;
	TWeakObjectPtr<USkyAtmosphereComponent> Atmo;
	TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
	TWeakObjectPtr<UVolumetricCloudComponent> Cloud;
	TWeakObjectPtr<APostProcessVolume> Ppv;
	UPROPERTY(Transient) TObjectPtr<UMaterialInstanceDynamic> CloudMid;
	TArray<TWeakObjectPtr<ULocalLightComponent>> Practicals;
	TArray<float> PracticalBase;

	FBRTodPreset From, Shown;
	int32 Current = 4;
	float Alpha = 1.0f;
	float LabelFlash = 0.0f;
	bool bBound = false;
	bool bInputBound = false;
	FDelegateHandle HudHandle;

	// -BRToDShots autotest (offscreen -game stills of every preset -> ue_shots/render2/game_*.png)
	bool bAutotest = false;
	int32 AutoStep = 0;
	float AutoT = 0.0f;
	UPROPERTY(Transient) TObjectPtr<class ACameraActor> AutoCam;
};
