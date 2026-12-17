#include "Weapon/BRWeaponTypes.h"
#include "Perf/BRPerfLoad.h"   // W11 STUTTER: no FlushAsyncLoading for assets that do not exist

#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/SoundBase.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Data/BRGameData.h"

namespace
{
FBRKick MakeKick(float Back, float Up, float Rise, float Side, float Roll, float Snap, float Settle, float CamRoll, float Fov, float Shake)
{
	FBRKick K;
	K.Back = Back; K.Up = Up; K.Rise = Rise; K.Side = Side; K.Roll = Roll; K.Snap = Snap; K.Settle = Settle;
	K.CamRoll = CamRoll; K.FovPunch = Fov; K.Shake = Shake;
	return K;
}

FBRPartGroup Group(std::initializer_list<const TCHAR*> Meshes, FVector PivotMm = FVector::ZeroVector, FRotator Rot = FRotator::ZeroRotator)
{
	FBRPartGroup G;
	for (const TCHAR* M : Meshes)
	{
		G.Meshes.Add(M);
	}
	G.PivotMm = PivotMm;
	G.Rotation = Rot;
	return G;
}

FBRFraming CodFrame(float Fov, FVector Pos, FVector Rot, float SupRoll, float SupFwd = 0.0f)
{
	// round 4 (HC-VIEWMODEL) CoD-style hip framing, tuned against CoD MW2019 particle-lighting-001 (ue_scripts/viewmodel3)
	FBRFraming F;
	F.bSet = true; F.VmFovDeg = Fov; F.HipPos = Pos; F.HipRot = Rot; F.SupportRollDeg = SupRoll; F.SupportFwdCm = SupFwd;
	return F;
}

FBRFraming WithSprint(FBRFraming F, FVector Pos, FVector Rot)
{
	// CoD tactical carry: the gun swings across the chest, muzzle up-left, still in view (legacy sprint dropped it out of frame)
	F.bSprint = true; F.SprintPos = Pos; F.SprintRot = Rot;
	return F;
}

TArray<FBRGunDef> BuildDefs()
{
	TArray<FBRGunDef> Out;
	const TArray<FString> Caps = {TEXT("cap_obj_mesh"), TEXT("cap_ocu_mesh")};
	{
		// p17 = Walther P38 scan (Phase 4). Anchors from guns/p17.glb.
		FBRGunDef G;
		G.Id = "p17"; G.DisplayName = TEXT("PISTOL 9mm (P38)"); G.Caliber = TEXT("9x19");
		G.MeshDir = TEXT("/Game/Guns/P17/p17/StaticMeshes");
		G.GripMm = FVector(15, -63, 41); G.EyeMm = FVector(0, 16.7, 591.6); G.MuzzleMm = FVector(0, 0, -138.0); G.FlashMm = FVector(0, 0, -138.5);
		G.Slide = Group({TEXT("scan_slide"), TEXT("slide_mesh"), TEXT("scan_safety"), TEXT("extractor_mesh"), TEXT("lci_mesh")});
		G.SlideTravelMm = 42.0f; G.SlideCycleS = 0.075f;
		// hammer is modelled down; the gun sits cocked (+62° about X at its pin, spur back)
		G.StaticPoses.Add(Group({TEXT("scan_hammer")}, FVector(0, -11.62, 64.82), FRotator(62.0, 0, 0)));
		G.VmFovDeg = 50.0f; G.HipPos = FVector(0.35, -0.10, 0.04); G.HipRot = FVector(1.0, 25.0, 10.0);
		G.SprintPos = FVector(0.0, -0.06, 0.06); G.SprintRot = FVector(-40.0, 15.0, 12.0); G.Lag = 0.8f; G.Bob = 1.0f;
		G.CodFrame = CodFrame(50.0f, FVector(0.20, -0.11, 0.0), FVector(1.0, 14.0, 4.0), 0.0f);
		G.CodFrame.ActionPushM = 0.06f;
		G.Kick = MakeKick(0.032f, 0.014f, 11.0f, 1.6f, 3.0f, 11.0f, 0.09f, 0.9f, 0.8f, 0.0f);
		G.AdsTimeS = 0.20f;
		G.GripR = {FVector(15, -63, 41), FVector(-0.32, -0.30, -0.90), FVector(0.94, -0.18, -0.28)};
		G.SupportL = {FVector(-17, -71, 27), FVector(0.45, -0.35, -0.82), FVector(-0.88, -0.36, -0.33)};
		G.ShoulderR = FVector(0.17, -0.225, 0.0); G.ShoulderL = FVector(-0.17, -0.225, 0.0);
		G.PoleR = FVector(0.6, -1.0, 0.1); G.PoleL = FVector(-0.6, -1.0, 0.1);
		G.SwayMrad = 3.5f; G.KickMrad = 90.0f; G.Moa = 3.5f; G.MvSdMs = 6.0f; G.Brake = 0.0f;
		G.ReloadS = 1.6f; G.FlashScale = 0.6f; G.FlashIntensity = 0.7f;
		G.ReloadS = 2.15f;
		G.Mag = Group({TEXT("scan_mag"), TEXT("mag_follower"), TEXT("mag_spring_mesh")});
		G.MagInsDir = FVector(0, -0.97579, 0.21852); G.MagInsLenMm = 125.0f;
		G.MagL = {FVector(-10, -96, 42), FVector(0.20, -0.30, -0.93), FVector(-0.98, -0.06, -0.19)};
		G.ChargeL = {FVector(0, 31, 46), FVector(0.89, -0.45, 0.0), FVector(0.45, 0.89, 0.0)};   // slide rear (overhand rack)
		// fp_arms.gd ANCHOR_CAL p17 grip_r {pos (0,0,8), rot (-25,0,0)}: palm rolled round the backstrap
		G.GripR = {FVector(17.6, -60.6, 48.2), FVector(-0.689, -0.196, -0.698), FVector(0.721, -0.289, -0.63)};
		// SUPPORT_STYLES p17 pistol: thumbs-forward (palm rotated 45 deg about the back-of-hand axis)
		G.SupportL = {FVector(-17, -71, 27), FVector(0.445, -0.86, -0.25), FVector(-0.875, -0.357, -0.327)};
		G.EjectPortMm = FVector(-7, 7, 14); G.EjectDir = FVector(-1.0, 0.65, 0.3); G.EjectSpeed = 3.2f;   // P38 ejects LEFT
		G.CaseMesh = TEXT("/Game/Imported/Guns/ammo/9x19_case/StaticMeshes/9x19_case_mesh.9x19_case_mesh"); G.BrassSound = TEXT("brass_small");
		G.MuzzleDevice = "pistol"; G.BurstM = 0.13f; G.Sparks = 6; G.FlashLenM = 0.05f; G.FlashWidM = 0.045f; G.StarM = 0.045f;
		G.LightGain = 0.3f; G.LightRangeM = 2.5f; G.GasN = 6; G.GasOpacity = 0.12f; G.GasSpeed = 5.0f; G.GasSizeM = 0.16f; G.GasLifeS = 1.8f;
		G.ReportGain = 0.8f;
		// W2 BODY: pistol at arm's length (the eye anchor is ~59 cm behind the breech), lowered below the line of sight at the
		// hip; sprint = close to the chest, muzzle down (offsets pivot about the grip)
		G.Body.AnimSet = "pistol";
		G.Body.HipPos = FVector(0.0, -0.13, 0.06); G.Body.HipRot = FVector(-4.0, 2.0, 0.0);
		G.Body.SprintPos = FVector(-0.04, -0.12, 0.30); G.Body.SprintRot = FVector(-65.0, 12.0, 0.0);
		Out.Add(G);
	}
	{
		FBRGunDef G;
		G.Id = "m700"; G.DisplayName = TEXT("BOLT .308 (Mosin-pattern scan) + 5-25x56"); G.Caliber = TEXT("308");
		G.MeshDir = TEXT("/Game/Imported/Guns/m700/StaticMeshes");
		G.SkipMeshes = {TEXT("pu_scope_mesh")};       // the scan's PU scope: hidden by GunModel
		G.ScopeDir = TEXT("/Game/Imported/Guns/scope_lr/StaticMeshes"); G.ScopeSkip = Caps;
		G.ScopeMountMm = FVector(0, 44.5, 256.0);
		G.GripMm = FVector(15, -40, 196); G.EyeMm = FVector(0, 44.5, 340.0); G.MuzzleMm = FVector(0, 0, -748.2); G.FlashMm = FVector(0, 0, -748.2);
		G.Slide = Group({TEXT("bolt_bar_scan"), TEXT("bolt_body_scan"), TEXT("cocking_piece_scan"), TEXT("extractor_mesh")});
		G.SlideTravelMm = 92.0f;
		G.BoltRot = Group({TEXT("bolt_body_scan")});
		G.bBoltAction = true; G.BoltCycleS = 0.95f;
		// Harris bipod folded forward (+88° about X at the hinges)
		G.StaticPoses.Add(Group({TEXT("bipod_l_mesh"), TEXT("bipod_l_ext_mesh"), TEXT("bipod_l_ext_dark_mesh")}, FVector(-26, -43.4, -430), FRotator(88.0, 0, 0)));
		G.StaticPoses.Add(Group({TEXT("bipod_r_mesh"), TEXT("bipod_r_ext_mesh"), TEXT("bipod_r_ext_dark_mesh")}, FVector(26, -43.4, -430), FRotator(88.0, 0, 0)));
		G.VmFovDeg = 44.0f; G.HipPos = FVector(0.20, -0.12, -0.36); G.HipRot = FVector(1.0, 8.0, -10.0);
		G.CodFrame = CodFrame(44.0f, FVector(0.11, -0.09, -0.08), FVector(4.0, 10.0, -4.0), -30.0f);
		G.CodFrame = WithSprint(G.CodFrame, FVector(0.0, -0.01, 0.02), FVector(5.0, 16.0, 28.0));
		G.CodFrame.ActionPushM = 0.03f;   // bolt cycle: a longer push over-extends the support arm (shoulder follow -> sleeve top in view)
		G.SprintPos = FVector(-0.01, -0.06, 0.03); G.SprintRot = FVector(-22.0, 26.0, 18.0); G.Lag = 1.3f; G.Bob = 1.1f;
		G.Kick = MakeKick(0.045f, 0.006f, 3.8f, 0.9f, 1.8f, 10.0f, 0.14f, 1.1f, 1.2f, 0.15f);
		G.AdsTimeS = 0.32f;
		G.GripR = {FVector(15, -40, 196), FVector(-0.35, -0.50, -0.80), FVector(0.86, 0.17, -0.48)};
		G.SupportL = {FVector(-5, -38, -290), FVector(0.75, 0.15, -0.65), FVector(0.02, -0.98, -0.20)};
		G.Reach = 0.22f;
		G.SwayMrad = 4.0f; G.KickMrad = 25.5f; G.Moa = 0.5f; G.MvSdMs = 3.0f; G.Brake = 0.0f;
		G.ReloadS = 2.2f; G.FlashScale = 1.1f; G.FlashIntensity = 1.0f;
		G.ReloadS = 3.3f;
		G.Mag = Group({TEXT("mag_box"), TEXT("mag_follower"), TEXT("mag_mesh")});
		G.MagInsDir = FVector(0, -1, 0); G.MagInsLenMm = 84.0f;
		G.MagL = {FVector(-17, -70, 48), FVector(0.14, -0.33, -0.93), FVector(-0.99, -0.05, -0.13)};
		// fp_arms.gd ANCHOR_CAL m700 bolt_knob (abs palm frame, rides bolt_rot)
		G.BoltKnob = {FVector(51, -35, 114), FVector(-0.3, 0.3, -0.9), FVector(0.95, 0.1, -0.3)};
		G.EjectPortMm = FVector(13, 4, 40); G.EjectDir = FVector(1.0, 0.55, 0.1); G.EjectSpeed = 2.6f;
		G.CaseMesh = TEXT("/Game/Imported/Guns/ammo/762x54r_case/StaticMeshes/case.case"); G.BrassSound = TEXT("brass_large");
		G.MuzzleDevice = "bare"; G.BurstM = 0.24f; G.Sparks = 12; G.FlashLenM = 0.12f; G.FlashWidM = 0.08f; G.StarM = 0.07f;
		G.LightGain = 0.8f; G.LightRangeM = 4.0f; G.GasN = 10; G.GasOpacity = 0.15f; G.GasSpeed = 12.0f; G.GasSizeM = 0.42f; G.GasLifeS = 3.2f;
		Out.Add(G);
	}
	{
		FBRGunDef G;
		G.Id = "ar15"; G.DisplayName = TEXT("AR-15 5.56 + 1-8x24 LPVO"); G.Caliber = TEXT("556");
		G.MeshDir = TEXT("/Game/Imported/Guns/ar15/StaticMeshes");
		G.ScopeDir = TEXT("/Game/Imported/Guns/scope_lpvo/StaticMeshes"); G.ScopeSkip = Caps;
		G.ScopeMountMm = FVector(0, 66.0, 196.0);
		G.GripMm = FVector(13, -74, 152); G.EyeMm = FVector(0, 66.0, 280.5); G.MuzzleMm = FVector(0, 0, -406.4); G.FlashMm = FVector(0, 0, -463.6);
		G.Slide = Group({TEXT("bcg_mesh"), TEXT("bolt_head_mesh")});
		G.SlideTravelMm = 85.0f; G.SlideCycleS = 0.06f;
		G.VmFovDeg = 46.0f; G.HipPos = FVector(0.18, -0.09, -0.30); G.HipRot = FVector(1.0, 6.0, -8.0);
		G.CodFrame = CodFrame(44.0f, FVector(0.095, -0.068, -0.04), FVector(5.0, 11.0, -4.0), -45.0f);
		G.CodFrame = WithSprint(G.CodFrame, FVector(0.0, -0.01, 0.02), FVector(6.0, 16.0, 30.0));
		G.CodFrame.ShoulderLOfs = FVector(-0.14, -0.06, 0.05);
		G.CodFrame.ActionPushM = 0.20f;   // charging-handle pull / mag change happen right in front of the eye in this framing   // forearm comes in from the left: back of the glove toward the eye
		G.KitDir = TEXT("/Game/BRWeapons/Hero/ar15kit/StaticMeshes");   // light + PEQ box + angled fore-grip + QD swivel
		G.SprintPos = FVector(-0.01, -0.06, 0.03); G.SprintRot = FVector(-24.0, 28.0, 20.0); G.Lag = 1.0f; G.Bob = 1.0f;
		G.Kick = MakeKick(0.024f, 0.004f, 2.4f, 0.8f, 1.2f, 13.0f, 0.07f, 0.5f, 0.6f, 0.0f);
		G.AdsTimeS = 0.26f;
		G.GripR = {FVector(13, -74, 152), FVector(-0.30, -0.35, -0.89), FVector(0.95, -0.20, -0.24)};
		G.SupportL = {FVector(-6, -29, -235), FVector(0.75, 0.20, -0.62), FVector(0.05, -0.97, -0.26)};
		G.Reach = 0.12f;
		G.SwayMrad = 3.0f; G.KickMrad = 22.0f; G.Moa = 1.6f; G.MvSdMs = 7.0f; G.Brake = 0.0f;
		G.ReloadS = 1.9f; G.FlashScale = 0.9f; G.FlashIntensity = 0.9f;
		G.ReloadS = 2.6f;
		G.Mag = Group({TEXT("mag_mesh"), TEXT("mag_follower")});
		G.MagInsDir = FVector(0, -1, 0); G.MagInsLenMm = 190.0f;
		G.MagL = {FVector(-16, -120, 22), FVector(0.10, -0.24, -0.97), FVector(-1.0, -0.02, -0.09)};
		G.Charge = Group({TEXT("charging_handle_mesh"), TEXT("ch_latch_mesh")}); G.ChargeTravelMm = 70.0f;
		// fp_arms.gd ANCHOR_CAL ar15 charge_l (abs): palm facing the shooter, index + middle hooked round the latch wing
		G.ChargeL = {FVector(-30, 24, 140), FVector(1.0, -0.15, 0.2), FVector(-0.2, 0.25, -1.0)};
		// SUPPORT_STYLES ar15: forend (pos 0,-8,0) at the hip, C-clamp (roll -55, dz -70) at ADS
		G.SupportL = {FVector(-6.4, -21.3, -233.0), FVector(0.755, 0.201, -0.624), FVector(0.046, -0.966, -0.256)};
		G.SupportAds = {FVector(-27.2, -11.7, -305.0), FVector(0.598, -0.503, -0.624), FVector(-0.765, -0.592, -0.256)};
		G.SupportPoseAds = "cclamp";
		G.EjectPortMm = FVector(13.8, 0, 25); G.EjectDir = FVector(1.0, 0.3, 0.45); G.EjectSpeed = 4.5f;
		G.CaseMesh = TEXT("/Game/Imported/Guns/ammo/556_case/StaticMeshes/556_case_mesh.556_case_mesh"); G.BrassSound = TEXT("brass_small");
		G.MuzzleDevice = "a2"; G.BurstM = 0.17f; G.Sparks = 10; G.FlashLenM = 0.09f; G.FlashWidM = 0.06f; G.StarM = 0.065f;
		G.LightGain = 0.5f; G.LightRangeM = 3.0f; G.GasN = 9; G.GasOpacity = 0.17f; G.GasSpeed = 10.0f; G.GasSizeM = 0.32f; G.GasLifeS = 2.6f;
		Out.Add(G);
	}
	{
		FBRGunDef G;
		G.Id = "m82"; G.DisplayName = TEXT(".50 BMG (M82) + 5-25x56"); G.Caliber = TEXT("50bmg");
		G.MeshDir = TEXT("/Game/Imported/Guns/m82/StaticMeshes");
		G.ScopeDir = TEXT("/Game/Imported/Guns/scope_lr/StaticMeshes"); G.ScopeSkip = Caps;
		G.ScopeMountMm = FVector(0, 68.0, 300.0);
		G.GripMm = FVector(14, -92, 240); G.EyeMm = FVector(0, 68.0, 384.0); G.MuzzleMm = FVector(0, 0, -737.0); G.FlashMm = FVector(0, 0, -872.0);
		G.Slide = Group({TEXT("bolt_carrier_mesh"), TEXT("bolt_carrier_dark_mesh")});
		G.SlideTravelMm = 150.0f; G.SlideCycleS = 0.11f;
		G.StaticPoses.Add(Group({TEXT("bipod_l_mesh"), TEXT("bipod_l_ext_mesh"), TEXT("bipod_l_ext_dark_mesh")}, FVector(-24, -35, -300), FRotator(88.0, 0, 0)));
		G.StaticPoses.Add(Group({TEXT("bipod_r_mesh"), TEXT("bipod_r_ext_mesh"), TEXT("bipod_r_ext_dark_mesh")}, FVector(24, -35, -300), FRotator(88.0, 0, 0)));
		G.VmFovDeg = 50.0f; G.HipPos = FVector(0.10, -0.09, -0.07); G.HipRot = FVector(2.0, 7.0, -6.0);
		G.CodFrame = CodFrame(50.0f, FVector(0.11, -0.095, -0.06), FVector(4.0, 10.0, -4.0), -30.0f);
		G.CodFrame = WithSprint(G.CodFrame, FVector(0.0, -0.02, 0.02), FVector(3.0, 14.0, 22.0));
		G.CodFrame.ActionPushM = 0.05f;
		G.CodFrame.SupportFwdCm = 60.0f; G.CodFrame.SupportUpCm = 5.0f;   // support hand forward on the fore-end (was under the stock, out of view)
		G.SprintPos = FVector(-0.01, -0.065, 0.02); G.SprintRot = FVector(-20.0, 22.0, 15.0); G.Lag = 1.8f; G.Bob = 1.3f;
		G.Kick = MakeKick(0.070f, 0.010f, 5.0f, 1.2f, 2.6f, 8.0f, 0.2f, 2.0f, 2.0f, 1.0f);
		G.AdsTimeS = 0.42f;
		G.GripR = {FVector(14, -92, 240), FVector(-0.30, -0.30, -0.90), FVector(0.95, -0.18, -0.26)};
		G.SupportL = {FVector(-6, -110, 470), FVector(0.70, 0.10, -0.70), FVector(-0.03, -0.98, -0.17)};
		G.ShoulderR = FVector(0.10, -0.135, 0.20); G.ShoulderL = FVector(-0.17, -0.19, 0.04);
		G.PoleR = FVector(0.6, -1.0, 0.2); G.PoleL = FVector(-0.3, -1.0, 0.1);
		G.SwayMrad = 7.0f; G.KickMrad = 40.0f; G.Moa = 1.0f; G.MvSdMs = 5.0f; G.Brake = 0.55f;
		G.ReloadS = 2.6f; G.FlashScale = 1.6f; G.FlashIntensity = 1.3f;
		G.ReloadS = 3.4f;
		G.Slide.Meshes.Add(TEXT("charging_handle_mesh"));   // the M82 charging knob rides the bolt carrier
		G.Mag = Group({TEXT("mag_mesh"), TEXT("mag_follower")});
		G.MagInsDir = FVector(0, -1, 0); G.MagInsLenMm = 130.0f;
		G.MagL = {FVector(-24, -105, 60), FVector(0.14, -0.28, -0.95), FVector(-0.99, -0.04, -0.14)};
		G.BoltKnob = {FVector(62, 6, 147), FVector(-0.6, 0.0, -0.8), FVector(0.8, 0.1, -0.6)};   // charging knob (rides the carrier)
		G.EjectPortMm = FVector(28, 0, 40); G.EjectDir = FVector(1.0, 0.35, 0.2); G.EjectSpeed = 5.0f;
		G.CaseMesh = TEXT("/Game/Imported/Guns/ammo/50bmg_case/StaticMeshes/50bmg_case_mesh.50bmg_case_mesh"); G.BrassSound = TEXT("brass_heavy");
		G.MuzzleDevice = "brake"; G.BurstM = 0.36f; G.Sparks = 22; G.FlashLenM = 0.3f; G.FlashWidM = 0.2f; G.StarM = 0.16f;
		G.LightGain = 1.5f; G.LightRangeM = 6.0f; G.GasN = 14; G.GasOpacity = 0.26f; G.GasSpeed = 18.0f; G.GasSizeM = 0.9f; G.GasLifeS = 4.2f;
		G.BrakeSideGas = 40; G.BrakeDust = 1.8f; G.ReportGain = 1.2f;
		Out.Add(G);
	}
	return Out;
}

// ─── W2 BODY: Config/BRData/body.json overrides (hot-reloaded) ─────────────────────────────────────────────────────
TArray<FBRGunDef>& MutableDefs()
{
	static TArray<FBRGunDef> Defs = BuildDefs();
	return Defs;
}

struct FBodyOverrides
{
	bool bInit = false;
	FDateTime Stamp;
	double NextPoll = 0.0;
	TSharedPtr<FJsonObject> Root;
	TMap<FString, TArray<float>> Fingers;   // 25 floats per key
};
FBodyOverrides& Ovr()
{
	static FBodyOverrides S;
	return S;
}

FString BodyJsonPath() { return BRData::Root() / TEXT("body.json"); }

FVector WeaponJVec(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, const FVector& Def)
{
	return O.IsValid() && O->HasField(Key) ? BRData::Vec(O, Key, Def) : Def;
}

void JAnchor(const TSharedPtr<FJsonObject>& G, const TCHAR* Key, FBRHandAnchor& A)
{
	const TSharedPtr<FJsonObject> O = BRData::Obj(G, Key);
	if (!O.IsValid())
	{
		return;
	}
	A.PosMm = WeaponJVec(O, TEXT("pos"), A.PosMm);
	A.Fingers = WeaponJVec(O, TEXT("fingers"), A.Fingers).GetSafeNormal();
	A.Back = WeaponJVec(O, TEXT("back"), A.Back).GetSafeNormal();
	// optional palm-frame rotation (deg about the palm's finger / back axes) and offset (mm, gun space)
	const FVector Ofs = WeaponJVec(O, TEXT("offset"), FVector::ZeroVector);
	A.PosMm += Ofs;
	const FVector R = WeaponJVec(O, TEXT("rot"), FVector::ZeroVector);   // [about fingers, about back, about side]
	if (!R.IsNearlyZero())
	{
		const FVector F = A.Fingers, B = A.Back, S = FVector::CrossProduct(B, F).GetSafeNormal();
		const FQuat Q = FQuat(F, FMath::DegreesToRadians(R.X)) * FQuat(B, FMath::DegreesToRadians(R.Y)) * FQuat(S, FMath::DegreesToRadians(R.Z));
		A.Fingers = Q.RotateVector(F).GetSafeNormal();
		A.Back = Q.RotateVector(B).GetSafeNormal();
	}
}

void ApplyBodyOverrides()
{
	FBodyOverrides& S = Ovr();
	TArray<FBRGunDef>& D = MutableDefs();
	const TArray<FBRGunDef> Fresh = BuildDefs();
	for (int32 I = 0; I < D.Num() && I < Fresh.Num(); ++I)
	{
		D[I] = Fresh[I];   // element-wise: the array never reallocates, FBRGunDef pointers stay valid
	}
	S.Fingers.Reset();
	S.Root.Reset();
	const FString Path = BodyJsonPath();
	if (!IFileManager::Get().FileExists(*Path))
	{
		return;
	}
	FString Err;
	S.Root = BRData::LoadJsonFile(Path, &Err);
	if (!S.Root.IsValid())
	{
		UE_LOG(LogTemp, Warning, TEXT("body.json: %s"), *Err);
		return;
	}
	if (const TSharedPtr<FJsonObject> Guns = BRData::Obj(S.Root, TEXT("guns")))
	{
		for (FBRGunDef& G : D)
		{
			const TSharedPtr<FJsonObject> O = BRData::Obj(Guns, G.Id.ToString());
			if (!O.IsValid())
			{
				continue;
			}
			JAnchor(O, TEXT("gripR"), G.GripR);
			JAnchor(O, TEXT("supportL"), G.SupportL);
			JAnchor(O, TEXT("supportAds"), G.SupportAds);
			JAnchor(O, TEXT("magL"), G.MagL);
			JAnchor(O, TEXT("chargeL"), G.ChargeL);
			JAnchor(O, TEXT("boltKnob"), G.BoltKnob);
			G.ShoulderR = WeaponJVec(O, TEXT("shoulderR"), G.ShoulderR);
			G.ShoulderL = WeaponJVec(O, TEXT("shoulderL"), G.ShoulderL);
			G.PoleR = WeaponJVec(O, TEXT("poleR"), G.PoleR);
			G.PoleL = WeaponJVec(O, TEXT("poleL"), G.PoleL);
			G.Reach = BRData::Num(O, TEXT("reach"), G.Reach);
			G.CodFrame.ShoulderROfs = WeaponJVec(O, TEXT("frameShoulderROfs"), G.CodFrame.ShoulderROfs);
			G.CodFrame.ShoulderLOfs = WeaponJVec(O, TEXT("frameShoulderLOfs"), G.CodFrame.ShoulderLOfs);
			G.CodFrame.SupportRollDeg = BRData::Num(O, TEXT("frameSupportRoll"), G.CodFrame.SupportRollDeg);
			G.CodFrame.SupportFwdCm = BRData::Num(O, TEXT("frameSupportFwd"), G.CodFrame.SupportFwdCm);
			G.CodFrame.SupportUpCm = BRData::Num(O, TEXT("frameSupportUp"), G.CodFrame.SupportUpCm);
			G.GripPose = FName(*BRData::Str(O, TEXT("gripPose"), G.GripPose.ToString()));
			G.TriggerPose = FName(*BRData::Str(O, TEXT("triggerPose"), G.TriggerPose.ToString()));
			G.SupportPose = FName(*BRData::Str(O, TEXT("supportPose"), G.SupportPose.ToString()));
			G.SupportPoseAds = FName(*BRData::Str(O, TEXT("supportPoseAds"), G.SupportPoseAds.ToString()));
			if (const TSharedPtr<FJsonObject> B = BRData::Obj(O, TEXT("body")))
			{
				G.Body.HipPos = WeaponJVec(B, TEXT("hipPos"), G.Body.HipPos);
				G.Body.HipRot = WeaponJVec(B, TEXT("hipRot"), G.Body.HipRot);
				G.Body.SprintPos = WeaponJVec(B, TEXT("sprintPos"), G.Body.SprintPos);
				G.Body.SprintRot = WeaponJVec(B, TEXT("sprintRot"), G.Body.SprintRot);
				G.Body.AnimSet = FName(*BRData::Str(B, TEXT("animSet"), G.Body.AnimSet.ToString()));
			}
		}
	}
	if (const TSharedPtr<FJsonObject> F = BRData::Obj(S.Root, TEXT("fingers")))
	{
		for (const auto& Kv : F->Values)
		{
			const FString KeyStr(*Kv.Key);   // FString or UE::TSharedString depending on the engine version
			const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
			if (!Kv.Value.IsValid() || !Kv.Value->TryGetArray(Rows) || !Rows)
			{
				continue;
			}
			TArray<float> A;
			A.Init(1e9f, 25);
			for (int32 R = 0; R < 5 && R < Rows->Num(); ++R)
			{
				const TArray<TSharedPtr<FJsonValue>>* Cols = nullptr;
				if ((*Rows)[R].IsValid() && (*Rows)[R]->TryGetArray(Cols) && Cols)
				{
					for (int32 C = 0; C < 5; ++C)
					{
						A[R * 5 + C] = C < Cols->Num() ? static_cast<float>((*Cols)[C]->AsNumber()) : 0.0f;
					}
				}
			}
			S.Fingers.Add(KeyStr, A);
		}
	}
	UE_LOG(LogTemp, Log, TEXT("body.json applied (%d finger overrides)"), S.Fingers.Num());
}
}

bool BRWeapon::ApplyOptic(FName GunId, const FBROpticDef& Optic)
{
	GunDefs();
	FBRGunDef* G = MutableDefs().FindByPredicate([GunId](const FBRGunDef& D) { return D.Id == GunId; });
	if (!G)
	{
		return false;
	}
	// the gun's own scope + eye anchor, captured the first time (the C++ table is the stock fit)
	struct FBase { FString ScopeDir; TArray<FString> Skip; FVector Mount, Eye; };
	static TMap<FName, FBase> Bases;
	FBase& B = Bases.FindOrAdd(GunId);
	if (B.ScopeDir.IsEmpty() && B.Skip.Num() == 0 && B.Eye.IsZero() && B.Mount.IsZero())
	{
		B.ScopeDir = G->ScopeDir;
		B.Skip = G->ScopeSkip;
		B.Mount = G->ScopeMountMm;
		B.Eye = G->EyeMm;
	}
	G->Optic = Optic;
	if (Optic.Kind == EBROpticKind::Scope && Optic.bUseGunScope)
	{
		G->ScopeDir = B.ScopeDir;
		G->ScopeSkip = B.Skip;
		G->ScopeMountMm = B.Mount;
	}
	else
	{
		G->ScopeDir.Reset();
	}
	G->EyeMm = Optic.bHasEye ? Optic.EyeMm : B.Eye;
	return true;
}

const TArray<FBRGunDef>& BRWeapon::GunDefs()
{
	TArray<FBRGunDef>& Defs = MutableDefs();
	FBodyOverrides& S = Ovr();
	if (!S.bInit)
	{
		S.bInit = true;
		S.Stamp = IFileManager::Get().GetTimeStamp(*BodyJsonPath());
		ApplyBodyOverrides();
	}
	return Defs;
}

bool BRWeapon::PollDataOverrides()
{
	GunDefs();
	FBodyOverrides& S = Ovr();
	const double Now = FPlatformTime::Seconds();
	if (Now < S.NextPoll)
	{
		return false;
	}
	S.NextPoll = Now + 1.0;
	const FDateTime T = IFileManager::Get().GetTimeStamp(*BodyJsonPath());
	if (T == S.Stamp)
	{
		return false;
	}
	S.Stamp = T;
	ApplyBodyOverrides();
	return true;
}

bool BRWeapon::FindFingerOverride(const FString& Key, float Out[5][5])
{
	GunDefs();
	const TArray<float>* A = Ovr().Fingers.Find(Key);
	if (!A)
	{
		return false;
	}
	for (int32 R = 0; R < 5; ++R)
	{
		if ((*A)[R * 5] < 1e8f)
		{
			for (int32 C = 0; C < 5; ++C)
			{
				Out[R][C] = (*A)[R * 5 + C];
			}
		}
	}
	return true;
}

static TAutoConsoleVariable<int32> CVarLegacyGrip(TEXT("br.vm.LegacyGrip"), 0, TEXT("W2 BODY A/B: 1 = round-4 grip (no palm contact / trigger IK / wrist-aware elbows), next gun switch."));
bool BRWeapon::LegacyGrip() { return CVarLegacyGrip.GetValueOnGameThread() != 0; }

TSharedPtr<FJsonObject> BRWeapon::BodyConfig()
{
	GunDefs();
	return Ovr().Root.IsValid() ? BRData::Obj(Ovr().Root, TEXT("body")) : nullptr;
}

// ─── round 4 (HC-VIEWMODEL): framing selection + live A/B offsets ───────────────────────────────────────────────────
namespace
{
TAutoConsoleVariable<int32> CVarVmFrame(TEXT("br.vm.Frame"), 1, TEXT("Viewmodel hip framing: 1 = round-4 CoD-style table (bigger, closer, lower right), 0 = legacy (rounds 1-3)."));
TAutoConsoleVariable<FString> CVarVmHipOfs(TEXT("br.vm.HipOfs"), TEXT(""), TEXT("Added to the hip framing: \"x y z rx ry rz\" (Godot camera m: x right, y up, z back; deg: muzzle up, muzzle left, roll left)."));
TAutoConsoleVariable<float> CVarVmFovOfs(TEXT("br.vm.FovOfs"), 0.0f, TEXT("Added to the viewmodel vertical FOV (deg)."));
TAutoConsoleVariable<FString> CVarVmShOfsR(TEXT("br.vm.ShOfsR"), TEXT(""), TEXT("Added to the right shoulder (Godot camera m \"x y z\")."));
TAutoConsoleVariable<float> CVarVmSupRoll(TEXT("br.vm.SupRoll"), 0.0f, TEXT("Added to the hip support-hand roll about the bore (deg, + = toward the left side)."));
TAutoConsoleVariable<float> CVarVmSupFwd(TEXT("br.vm.SupFwd"), 0.0f, TEXT("Added to the hip support-hand position along the bore (cm, + = toward the muzzle)."));
TAutoConsoleVariable<FString> CVarVmSprintOfs(TEXT("br.vm.SprintOfs"), TEXT(""), TEXT("Added to the sprint pose: \"x y z rx ry rz\" (Godot camera m / deg)."));
TAutoConsoleVariable<float> CVarVmActPush(TEXT("br.vm.ActPush"), -1.0f, TEXT("Reload / bolt-cycle push-out of the gun (m); < 0 = framing table value."));
TAutoConsoleVariable<float> CVarVmSupUp(TEXT("br.vm.SupUp"), 0.0f, TEXT("Added to the hip support-hand height (cm, gun up)."));
TAutoConsoleVariable<FString> CVarVmShOfsL(TEXT("br.vm.ShOfsL"), TEXT(""), TEXT("Added to the left shoulder (Godot camera m \"x y z\")."));

int32 ParseFloats(const FString& S, float* Out, int32 Max)
{
	TArray<FString> Tok;
	S.ParseIntoArrayWS(Tok);
	int32 N = 0;
	for (; N < Max && N < Tok.Num(); ++N)
	{
		Out[N] = FCString::Atof(*Tok[N]);
	}
	for (int32 I = N; I < Max; ++I)
	{
		Out[I] = 0.0f;
	}
	return N;
}
}

FBRFraming BRWeapon::GetFraming(const FBRGunDef& G)
{
	FBRFraming F;
	float V6[6];
	if (CVarVmFrame.GetValueOnAnyThread() != 0 && G.CodFrame.bSet)
	{
		F = G.CodFrame;
	}
	else
	{
		F.VmFovDeg = G.VmFovDeg;
		F.HipPos = G.HipPos;
		F.HipRot = G.HipRot;
		F.ActionPushM = 0.0f;
	}
	if (!F.bSprint)
	{
		F.SprintPos = G.SprintPos;
		F.SprintRot = G.SprintRot;
	}
	if (ParseFloats(CVarVmSprintOfs.GetValueOnAnyThread(), V6, 6) > 0)
	{
		F.SprintPos += FVector(V6[0], V6[1], V6[2]);
		F.SprintRot += FVector(V6[3], V6[4], V6[5]);
	}
	if (CVarVmActPush.GetValueOnAnyThread() >= 0.0f)
	{
		F.ActionPushM = CVarVmActPush.GetValueOnAnyThread();
	}
	F.bSet = true;
	float V[6];
	if (ParseFloats(CVarVmHipOfs.GetValueOnAnyThread(), V, 6) > 0)
	{
		F.HipPos += FVector(V[0], V[1], V[2]);
		F.HipRot += FVector(V[3], V[4], V[5]);
	}
	F.VmFovDeg += CVarVmFovOfs.GetValueOnAnyThread();
	F.SupportRollDeg += CVarVmSupRoll.GetValueOnAnyThread();
	F.SupportFwdCm += CVarVmSupFwd.GetValueOnAnyThread();
	F.SupportUpCm += CVarVmSupUp.GetValueOnAnyThread();
	if (ParseFloats(CVarVmShOfsR.GetValueOnAnyThread(), V, 3) > 0)
	{
		F.ShoulderROfs += FVector(V[0], V[1], V[2]);
	}
	if (ParseFloats(CVarVmShOfsL.GetValueOnAnyThread(), V, 3) > 0)
	{
		F.ShoulderLOfs += FVector(V[0], V[1], V[2]);
	}
	return F;
}

const FBRGunDef* BRWeapon::FindGun(FName Id)
{
	for (const FBRGunDef& G : GunDefs())
	{
		if (G.Id == Id)
		{
			return &G;
		}
	}
	return nullptr;
}

FVector BRWeapon::GustWind(const FVector& MeanCmS, float Gust, const FVector& PosCm, double TimeS)
{
	if (Gust <= 0.0f)
	{
		return FVector(MeanCmS.X, MeanCmS.Y, 0.0);
	}
	// Godot frame: m.x = UE Y, m.z = −UE X, z (m) = −UE X / 100
	const double MX = MeanCmS.Y, MZ = -MeanCmS.X;
	const double Z = -PosCm.X / 100.0;
	const double T = TimeS;
	const double F = 1.0 + Gust * (0.55 * FMath::Sin(0.31 * T + Z * 0.0043) + 0.3 * FMath::Sin(0.83 * T + 1.7 - Z * 0.011) +
	                               0.15 * FMath::Sin(2.1 * T + Z * 0.03));
	const double Da = Gust * 0.35 * FMath::Sin(0.19 * T + Z * 0.0021 + 0.5);
	const double C = FMath::Cos(Da), S = FMath::Sin(Da);
	const double RX = (MX * C - MZ * S) * F;
	const double RZ = (MX * S + MZ * C) * F;
	return FVector(-RZ, RX, 0.0);
}

USoundBase* BRWeapon::LoadSound(const FString& Name)
{
	static TMap<FString, TWeakObjectPtr<USoundBase>> Cache;
	if (TWeakObjectPtr<USoundBase>* Found = Cache.Find(Name))
	{
		if (Found->IsValid())
		{
			return Found->Get();
		}
	}
	const FString Path = FString::Printf(TEXT("/Game/BRWeapons/Audio/SW_%s.SW_%s"), *Name, *Name);
	USoundBase* S = BRPerfLoad::LoadIfExists<USoundBase>(Path);   // W11 STUTTER (missing variants _5.._8 cost a FlushAsyncLoading each)
	Cache.Add(Name, S);
	return S;
}

void BRWeapon::PlaySound2D(const UObject* WorldContext, const FString& Name, float Volume, float Pitch)
{
	if (USoundBase* S = LoadSound(Name))
	{
		UGameplayStatics::PlaySound2D(WorldContext, S, Volume, Pitch);
	}
}

USoundBase* BRWeapon::LoadVariant(const FString& Prefix)
{
	static TMap<FString, TArray<TWeakObjectPtr<USoundBase>>> Cache;
	static TMap<FString, int32> Last;
	TArray<TWeakObjectPtr<USoundBase>>* Found = Cache.Find(Prefix);
	// Map changes and garbage collection can invalidate individual variants.
	if (Found && Found->ContainsByPredicate([](const TWeakObjectPtr<USoundBase>& Sound) { return !Sound.IsValid(); }))
	{
		Cache.Remove(Prefix);
		Found = nullptr;
	}
	if (!Found)
	{
		TArray<TWeakObjectPtr<USoundBase>> List;
		for (int32 I = 1; I <= 8; ++I)
		{
			if (USoundBase* S = LoadSound(FString::Printf(TEXT("%s_%d"), *Prefix, I)))
			{
				List.Add(S);
			}
		}
		if (List.Num() == 0)
		{
			if (USoundBase* S = LoadSound(Prefix))
			{
				List.Add(S);
			}
		}
		Found = &Cache.Add(Prefix, List);
	}
	if (Found->Num() == 0)
	{
		return nullptr;
	}
	// random, no immediate repeat (Godot AudioStreamRandomizer)
	int32& L = Last.FindOrAdd(Prefix, -1);
	int32 I = FMath::RandRange(0, Found->Num() - 1);
	if (Found->Num() > 1 && I == L)
	{
		I = (I + 1) % Found->Num();
	}
	L = I;
	return (*Found)[I].Get();
}

bool BRWeapon::PlayFoley(const UObject* WorldContext, const FString& Name, FName GunId, float Volume)
{
	USoundBase* S = nullptr;
	if (!GunId.IsNone())
	{
		S = LoadVariant(FString::Printf(TEXT("%s_%s"), *GunId.ToString(), *Name));
	}
	if (!S)
	{
		S = LoadVariant(Name);
	}
	if (!S)
	{
		return false;
	}
	UGameplayStatics::PlaySound2D(WorldContext, S, Volume * FMath::FRandRange(0.89f, 1.0f), FMath::FRandRange(0.97f, 1.03f));
	return true;
}

FTransform BRWeapon::AnchorFrame(const FBRHandAnchor& A)
{
	return FTransform(FRotationMatrix::MakeFromXZ(GunAxis(A.Fingers).GetSafeNormal(), GunAxis(A.Back).GetSafeNormal()).ToQuat(), GunMmToRoot(A.PosMm));
}
