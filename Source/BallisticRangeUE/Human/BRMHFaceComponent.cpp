// BRMHFaceComponent.cpp — W9 MHRIG (owner). A MetaHuman face on a BR human; see BRMHFaceComponent.h (contract) and
// Config/BRData/Human/mh_face.json (tunables). Data: Config/BRData/Human/mh_faces.json (MHGEN), mh_skin.json (MHGORE).
//
// Pipeline per human (all on the game thread except the anim evaluation):
//   BRFace (TG_PrePhysics: affect / blinks / gaze / lip sync -> ARKit-52 + 15 viseme weights on the old head)
//     -> THIS (TG_PrePhysics, after BRFace): bridge (BRFace weights -> ARKit inputs, visemes as ARKit combos, BRFace
//        gaze -> eye fixation point) + MHEXPR's SetARKit / SetControl / SetGazeWorld -> rig controls
//        (ARKit -> CTRL_expressions_* through PA_MetaHuman_ARKit_Mapping, read once at runtime) -> anim instance curves
//     -> the face SKM (TG_PostPhysics: after the body's physics blend, so ragdoll / BEHAVIOR head turns are final):
//        UBRMHFaceAnimInstance copies the body pose by bone name + writes the curves; the post-process AnimBP
//        (ABP_Face_PostProcess: RigLogic) evaluates joints, blend shapes and the animated-map material curves
//        (wrinkles / blood flow; USkeletalMeshComponent applies those to the face MIDs created here).
// The old head section stays (GORE / BLOOD / BRFace use it) but is taken out of every render pass while the MetaHuman
// head is shown (it stays "visible" so BRFace keeps updating it: BRFace skips hidden heads).
#include "Human/BRMHFaceComponent.h"

#include "AnimationRuntime.h"
#include "Animation/AnimInstance.h"
#include "Animation/PoseAsset.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PrimitiveComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Human/BRFaceComponent.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRMHFaceAnim.h"
#include "LODSyncInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"   // W13 HAIR
#include "Engine/GameViewportClient.h"   // W13 HAIR
#include "Weapon/BRWeaponCharacter.h"   // W13 HAIR: the scope lens view (read only)
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRMH, Log, All);
// W11 FLOAT: hair a severed head took (tag BRGoreHidden, set by BRGoreMH) stays hidden on the body; 0 = old behaviour (A/B)
static TAutoConsoleVariable<int32> CVarBRMHGoreHairStay(TEXT("br.mh.GoreHairStay"), 1, TEXT("W11 FLOAT: 1 (default) = hair that left with a severed head is never shown again on the body by the hair LOD switch; 0 = old behaviour."));
// W13 HAIR: MetaHuman hair vanished at normal viewing distances. The W9 'Optimized' groom build kept cards only for groom LOD 1 / 3 and
// helmet meshes only for LOD 5 / 7, while every groom's LOD table picks S S C C C M M M by screen size: LOD 2 / 4 / 6 had no geometry =
// bald bands (e.g. 6-9 m at a 55-90 deg view). The fixed copies (every LOD with geometry) live in <Grooms dir>_W13 (mh_face.json
// hair.groomDir); rollback switches below (0 = old behaviour). Applies to people set up after the change (key H / respawn).
static TAutoConsoleVariable<int32> CVarBRMHHairGroomDir(TEXT("br.mh.HairGroomDir"), 1, TEXT("W13 HAIR: 1 (default) = load each groom / binding from mh_face.json hair.groomDir (the Grooms_W13 copies: every groom LOD has geometry) when that copy exists; 0 = the W9 grooms (LOD 2 / 4 / 6 without geometry). New people only (key H)."));
static TAutoConsoleVariable<int32> CVarBRMHHairHelmet(TEXT("br.mh.HairHelmet"), 1, TEXT("W13 HAIR: 1 (default) = mh_face.json hair.helmetParams material overrides on the helmet (groom LOD 5-7) MIDs (gray hair: M_hair_v4's whiteness needs a per-strand seed the helmet mesh lacks, so a gray groom's helmet rendered brown); 0 = the groom's own helmet material. New people only (key H)."));
static TAutoConsoleVariable<int32> CVarBRMHHairScope(TEXT("br.mh.HairScope"), 1, TEXT("Use the scope field of view for both facial and hair detail inside its lens. Set 0 for the main camera only."));

namespace BRMHFaceImpl
{
	static const TCHAR* GARKitName[52] = {
		TEXT("browDownLeft"), TEXT("browDownRight"), TEXT("browInnerUp"), TEXT("browOuterUpLeft"), TEXT("browOuterUpRight"), TEXT("cheekPuff"),
		TEXT("cheekSquintLeft"), TEXT("cheekSquintRight"), TEXT("eyeBlinkLeft"), TEXT("eyeBlinkRight"), TEXT("eyeLookDownLeft"),
		TEXT("eyeLookDownRight"), TEXT("eyeLookInLeft"), TEXT("eyeLookInRight"), TEXT("eyeLookOutLeft"), TEXT("eyeLookOutRight"),
		TEXT("eyeLookUpLeft"), TEXT("eyeLookUpRight"), TEXT("eyeSquintLeft"), TEXT("eyeSquintRight"), TEXT("eyeWideLeft"), TEXT("eyeWideRight"),
		TEXT("jawForward"), TEXT("jawLeft"), TEXT("jawOpen"), TEXT("jawRight"), TEXT("mouthClose"), TEXT("mouthDimpleLeft"),
		TEXT("mouthDimpleRight"), TEXT("mouthFrownLeft"), TEXT("mouthFrownRight"), TEXT("mouthFunnel"), TEXT("mouthLeft"),
		TEXT("mouthLowerDownLeft"), TEXT("mouthLowerDownRight"), TEXT("mouthPressLeft"), TEXT("mouthPressRight"), TEXT("mouthPucker"),
		TEXT("mouthRight"), TEXT("mouthRollLower"), TEXT("mouthRollUpper"), TEXT("mouthShrugLower"), TEXT("mouthShrugUpper"),
		TEXT("mouthSmileLeft"), TEXT("mouthSmileRight"), TEXT("mouthStretchLeft"), TEXT("mouthStretchRight"), TEXT("mouthUpperUpLeft"),
		TEXT("mouthUpperUpRight"), TEXT("noseSneerLeft"), TEXT("noseSneerRight"), TEXT("tongueOut")};
	// BRFace viseme morph names (Meta 15 set), same order as BRFaceComponent's channels 52..66
	static const TCHAR* GVisemeMorph[15] = {TEXT("viseme_sil"), TEXT("viseme_PP"), TEXT("viseme_FF"), TEXT("viseme_TH"), TEXT("viseme_DD"),
	                                        TEXT("viseme_kk"), TEXT("viseme_CH"), TEXT("viseme_SS"), TEXT("viseme_nn"), TEXT("viseme_RR"),
	                                        TEXT("viseme_aa"), TEXT("viseme_E"), TEXT("viseme_I"), TEXT("viseme_O"), TEXT("viseme_U")};
	static const TCHAR* GVisemeKey[15] = {TEXT("sil"), TEXT("PP"), TEXT("FF"), TEXT("TH"), TEXT("DD"), TEXT("kk"), TEXT("CH"), TEXT("SS"),
	                                      TEXT("nn"), TEXT("RR"), TEXT("aa"), TEXT("E"), TEXT("ih"), TEXT("oh"), TEXT("ou")};

	static int32 ARKitIndex(const FString& S)
	{
		for (int32 i = 0; i < 52; ++i)
		{
			if (S.Equals(GARKitName[i], ESearchCase::IgnoreCase))
			{
				return i;
			}
		}
		return INDEX_NONE;
	}

	/** One eye control and what one unit of it does to that eye (deg; yaw + toward the person's left, pitch + up). */
	struct FEyeCtrl
	{
		FName Ctrl;
		int32 Eye = 0;   // 0 left, 1 right
		float YawPerUnit = 0.f;
		float PitchPerUnit = 0.f;
	};

	struct FCfg
	{
		int32 Version = -1;
		bool bEnabled = true;
		FString HideMode = TEXT("renderflags");
		FName OldHeadSection = TEXT("head");
		TArray<FString> OldKeepNoGroom = {TEXT("hair")};   // old head slots kept when the face has no grooms
		FString PostProcessDefault = TEXT("/MetaHumanCharacter/Face/ABP_Face_PostProcess.ABP_Face_PostProcess_C");
		FString ARKitPoseAsset = TEXT("/MetaHumanCharacter/Face/ARKit/PA_MetaHuman_ARKit_Mapping.PA_MetaHuman_ARKit_Mapping");
		bool bPPUsingCopyPose = true;
		bool bTickPoseOnlyWhenRendered = true;
		// LOD / rate
		TArray<float> LodDistM;   // LOD i used up to LodDistM[i] metres (the last LOD beyond)
		TMap<int32, TArray<float>> LodDistByCount;   // per face LOD count (e.g. the 4-LOD "Optimized" MetaHuman builds)
		float LodHystM = 0.4f;
		int32 MinLod = 0, MaxLod = 7;
		float RigMaxM = 40.f;     // beyond: no RigLogic (post-process off), neutral face
		float FullRateM = 8.f, Rate30M = 15.f, Rate15M = 30.f, HiddenHz = 4.f;
		// hair
		float StrandsMaxM = 3.f;
		float HairMaxM = 60.f;
		int32 DefaultCardsLod = -1;
		FString HairGroomDir;          // W13 HAIR: "Grooms_W13" = load <...>/Grooms_W13/<name> instead of <...>/Grooms/<name> when it exists
		float HairScopeMarginDeg = 1.f;   // W13 HAIR: a head counts as "in the scope view" within the lens half FOV + this
		TSharedPtr<FJsonObject> HairHelmetParams;   // W13 HAIR: {"<groom asset name>": {"<scalar>": v, "<vector>": [r, g, b]}} on the helmet MIDs
		// bridge
		bool bBridge = true;
		float BridgeGain = 1.f;
		float VisemeGain = 1.f;
		TArray<TArray<TPair<int32, float>>> Visemes;   // 15 -> ARKit unit weights
		TArray<uint8> BridgeSkip;                       // per ARKit unit: 1 = not bridged (eyeLook*: the gaze solve drives the eyes)
		// gaze
		bool bGaze = true;
		FName EyeBoneL = TEXT("FACIAL_L_Eye"), EyeBoneR = TEXT("FACIAL_R_Eye"), HeadBone = TEXT("head");
		TArray<FEyeCtrl> EyeCtrls;
		float MaxYawDeg = 35.f, MaxUpDeg = 25.f, MaxDownDeg = 30.f, DefaultFixCm = 300.f, MatchDeg = 12.f;
		// materials
		TArray<TPair<FString, EBRMHMat>> SlotPatterns;
		// sever
		bool bSeverHide = false;   // MHGORE hides the head itself (SetHeadHidden) when the skull pieces exist
		// alignment default when the entry has none: "none" | bone name
		FString AlignDefault = TEXT("none");
		TMap<FName, float> ConstControls;
		// fallback ARKit map (when the pose asset is missing)
		TSharedPtr<FJsonObject> ARKitFallback;
		// rows ADDED to the map (units the MetaHuman mapping asset lacks, e.g. mouthClose)
		TSharedPtr<FJsonObject> ARKitExtra;
	};
	static FCfg GCfg;

	static void DefaultVisemes(FCfg& C)
	{
		// Meta / Oculus 15 visemes approximated as ARKit combos (Oculus Lipsync viseme reference images; jaw from the
		// vowel height, lips from rounding / spreading). Tunable in mh_face.json bridge.visemes.
		auto Set = [&C](int32 V, std::initializer_list<TPair<const TCHAR*, float>> L)
		{
			for (const TPair<const TCHAR*, float>& P : L)
			{
				const int32 U = ARKitIndex(P.Key);
				if (U != INDEX_NONE)
				{
					C.Visemes[V].Add(TPair<int32, float>(U, P.Value));
				}
			}
		};
		C.Visemes.SetNum(15);
		Set(1, {{TEXT("mouthClose"), 0.55f}, {TEXT("mouthPressLeft"), 0.35f}, {TEXT("mouthPressRight"), 0.35f}, {TEXT("jawOpen"), 0.04f}});
		Set(2, {{TEXT("mouthRollLower"), 0.55f}, {TEXT("mouthUpperUpLeft"), 0.2f}, {TEXT("mouthUpperUpRight"), 0.2f}, {TEXT("jawOpen"), 0.08f}});
		Set(3, {{TEXT("jawOpen"), 0.14f}, {TEXT("tongueOut"), 0.35f}, {TEXT("mouthLowerDownLeft"), 0.1f}, {TEXT("mouthLowerDownRight"), 0.1f}});
		Set(4, {{TEXT("jawOpen"), 0.2f}, {TEXT("mouthStretchLeft"), 0.15f}, {TEXT("mouthStretchRight"), 0.15f}});
		Set(5, {{TEXT("jawOpen"), 0.26f}, {TEXT("mouthStretchLeft"), 0.2f}, {TEXT("mouthStretchRight"), 0.2f}});
		Set(6, {{TEXT("mouthFunnel"), 0.5f}, {TEXT("mouthPucker"), 0.25f}, {TEXT("jawOpen"), 0.16f}, {TEXT("mouthShrugUpper"), 0.15f}});
		Set(7, {{TEXT("mouthStretchLeft"), 0.35f}, {TEXT("mouthStretchRight"), 0.35f}, {TEXT("jawOpen"), 0.08f}, {TEXT("mouthSmileLeft"), 0.15f},
		        {TEXT("mouthSmileRight"), 0.15f}});
		Set(8, {{TEXT("jawOpen"), 0.16f}, {TEXT("mouthClose"), 0.08f}, {TEXT("mouthStretchLeft"), 0.1f}, {TEXT("mouthStretchRight"), 0.1f}});
		Set(9, {{TEXT("mouthFunnel"), 0.3f}, {TEXT("mouthPucker"), 0.3f}, {TEXT("jawOpen"), 0.14f}});
		Set(10, {{TEXT("jawOpen"), 0.58f}, {TEXT("mouthLowerDownLeft"), 0.25f}, {TEXT("mouthLowerDownRight"), 0.25f}, {TEXT("mouthStretchLeft"), 0.1f},
		         {TEXT("mouthStretchRight"), 0.1f}});
		Set(11, {{TEXT("jawOpen"), 0.32f}, {TEXT("mouthStretchLeft"), 0.32f}, {TEXT("mouthStretchRight"), 0.32f}, {TEXT("mouthSmileLeft"), 0.18f},
		         {TEXT("mouthSmileRight"), 0.18f}});
		Set(12, {{TEXT("jawOpen"), 0.18f}, {TEXT("mouthStretchLeft"), 0.38f}, {TEXT("mouthStretchRight"), 0.38f}, {TEXT("mouthSmileLeft"), 0.25f},
		         {TEXT("mouthSmileRight"), 0.25f}});
		Set(13, {{TEXT("jawOpen"), 0.42f}, {TEXT("mouthFunnel"), 0.6f}, {TEXT("mouthPucker"), 0.15f}});
		Set(14, {{TEXT("mouthPucker"), 0.75f}, {TEXT("mouthFunnel"), 0.35f}, {TEXT("jawOpen"), 0.12f}});
	}

	static void DefaultEyeCtrls(FCfg& C)
	{
		// PA_MetaHuman_ARKit_Mapping: EyeLookOutLeft -> CTRL_expressions_eyeLookLeftL, EyeLookInLeft -> ...eyeLookRightL, so
		// "Left"/"Right" = the person's left / right. Deg per unit: measured with br.mh.EyeCal (mh_face.json gaze.controls).
		C.EyeCtrls.Reset();
		auto Add = [&C](const TCHAR* N, int32 Eye, float Y, float P)
		{
			FEyeCtrl E;
			E.Ctrl = FName(N);
			E.Eye = Eye;
			E.YawPerUnit = Y;
			E.PitchPerUnit = P;
			C.EyeCtrls.Add(E);
		};
		Add(TEXT("CTRL_expressions_eyeLookLeftL"), 0, 30.f, 0.f);
		Add(TEXT("CTRL_expressions_eyeLookRightL"), 0, -30.f, 0.f);
		Add(TEXT("CTRL_expressions_eyeLookUpL"), 0, 0.f, 25.f);
		Add(TEXT("CTRL_expressions_eyeLookDownL"), 0, 0.f, -30.f);
		Add(TEXT("CTRL_expressions_eyeLookLeftR"), 1, 30.f, 0.f);
		Add(TEXT("CTRL_expressions_eyeLookRightR"), 1, -30.f, 0.f);
		Add(TEXT("CTRL_expressions_eyeLookUpR"), 1, 0.f, 25.f);
		Add(TEXT("CTRL_expressions_eyeLookDownR"), 1, 0.f, -30.f);
	}

	static const FCfg& Cfg()
	{
		const int32 Ver = BRData::Version();
		if (GCfg.Version == Ver)
		{
			return GCfg;
		}
		FCfg C;
		C.Version = Ver;
		C.LodDistM = {2.5f, 4.5f, 8.f, 13.f, 20.f, 30.f, 45.f};
		DefaultVisemes(C);
		DefaultEyeCtrls(C);
		C.BridgeSkip.SetNumZeroed(52);
		for (int32 u = 0; u < 52; ++u)
		{
			C.BridgeSkip[u] = FString(GARKitName[u]).StartsWith(TEXT("eyeLook")) ? 1 : 0;
		}
		C.SlotPatterns = {{TEXT("lash"), EBRMHMat::Hair},  {TEXT("brow"), EBRMHMat::Hair},   {TEXT("hair"), EBRMHMat::Hair},
		                  {TEXT("beard"), EBRMHMat::Hair}, {TEXT("mustache"), EBRMHMat::Hair}, {TEXT("fuzz"), EBRMHMat::Hair},
		                  {TEXT("peach"), EBRMHMat::Hair}, {TEXT("teeth"), EBRMHMat::Mouth}, {TEXT("saliva"), EBRMHMat::Mouth},
		                  {TEXT("tongue"), EBRMHMat::Mouth}, {TEXT("mouth"), EBRMHMat::Mouth}, {TEXT("eye"), EBRMHMat::Eyes},
		                  {TEXT("cartilage"), EBRMHMat::Eyes}, {TEXT("tear"), EBRMHMat::Eyes},  {TEXT("occlusion"), EBRMHMat::Eyes},
		                  {TEXT("head"), EBRMHMat::Skin},  {TEXT("skin"), EBRMHMat::Skin}};
		const TSharedPtr<FJsonObject> J = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_face.json"));
		if (J.IsValid())
		{
			auto N = [&J](const TCHAR* K, float D) { return static_cast<float>(BRData::Num(J, K, D)); };
			C.bEnabled = BRData::Bool(J, TEXT("enabled"), true);
			C.HideMode = BRData::Str(J, TEXT("oldHead.hide"), C.HideMode);
			C.OldHeadSection = FName(*BRData::Str(J, TEXT("oldHead.section"), TEXT("head")));
			const TArray<TSharedPtr<FJsonValue>>* Keep = nullptr;
			if (const TSharedPtr<FJsonObject> Oh = BRData::Obj(J, TEXT("oldHead")))
			{
				if (Oh->TryGetArrayField(TEXT("keepSlotsWithoutGrooms"), Keep) && Keep)
				{
					C.OldKeepNoGroom.Reset();
					for (const TSharedPtr<FJsonValue>& V : *Keep)
					{
						if (V.IsValid())
						{
							C.OldKeepNoGroom.Add(V->AsString().ToLower());
						}
					}
				}
			}
			C.PostProcessDefault = BRData::Str(J, TEXT("anim.postProcessDefault"), C.PostProcessDefault);
			C.bPPUsingCopyPose = BRData::Bool(J, TEXT("anim.ppUsingCopyPose"), C.bPPUsingCopyPose);
			C.bTickPoseOnlyWhenRendered = BRData::Bool(J, TEXT("anim.tickPoseOnlyWhenRendered"), C.bTickPoseOnlyWhenRendered);
			C.ARKitPoseAsset = BRData::Str(J, TEXT("arkit.poseAsset"), C.ARKitPoseAsset);
			C.ARKitFallback = BRData::Obj(J, TEXT("arkit.fallbackMap"));
			C.ARKitExtra = BRData::Obj(J, TEXT("arkit.extra"));
			if (const TSharedPtr<FJsonObject> Lod = BRData::Obj(J, TEXT("lod")))
			{
				const TArray<TSharedPtr<FJsonValue>>* D = nullptr;
				if (Lod->TryGetArrayField(TEXT("distM"), D) && D && D->Num() > 0)
				{
					C.LodDistM.Reset();
					for (const TSharedPtr<FJsonValue>& V : *D)
					{
						C.LodDistM.Add(V.IsValid() ? static_cast<float>(V->AsNumber()) : 1000.f);
					}
				}
			}
			if (const TSharedPtr<FJsonObject> Bc = BRData::Obj(J, TEXT("lod.distMByLodCount")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : Bc->Values)
				{
					const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
					if (KV.Key.IsNumeric() && KV.Value.IsValid() && KV.Value->TryGetArray(A) && A)
					{
						TArray<float>& T = C.LodDistByCount.Add(FCString::Atoi(*KV.Key));
						for (const TSharedPtr<FJsonValue>& V : *A)
						{
							T.Add(V.IsValid() ? static_cast<float>(V->AsNumber()) : 1000.f);
						}
					}
				}
			}
			C.LodHystM = N(TEXT("lod.hysteresisM"), C.LodHystM);
			C.MinLod = static_cast<int32>(N(TEXT("lod.minLod"), C.MinLod));
			C.MaxLod = static_cast<int32>(N(TEXT("lod.maxLod"), C.MaxLod));
			C.RigMaxM = N(TEXT("lod.rigLogicMaxM"), C.RigMaxM);
			C.FullRateM = N(TEXT("rate.fullM"), C.FullRateM);
			C.Rate30M = N(TEXT("rate.hz30M"), C.Rate30M);
			C.Rate15M = N(TEXT("rate.hz15M"), C.Rate15M);
			C.HiddenHz = N(TEXT("rate.hiddenHz"), C.HiddenHz);
			C.StrandsMaxM = N(TEXT("hair.strandsMaxM"), C.StrandsMaxM);
			C.HairMaxM = N(TEXT("hair.maxM"), C.HairMaxM);
			C.DefaultCardsLod = static_cast<int32>(N(TEXT("hair.cardsLod"), C.DefaultCardsLod));
			C.HairGroomDir = BRData::Str(J, TEXT("hair.groomDir"), C.HairGroomDir);   // W13 HAIR
			C.HairScopeMarginDeg = N(TEXT("hair.scopeMarginDeg"), C.HairScopeMarginDeg);   // W13 HAIR
			C.HairHelmetParams = BRData::Obj(J, TEXT("hair.helmetParams"));   // W13 HAIR
			C.bBridge = BRData::Bool(J, TEXT("bridge.enabled"), C.bBridge);
			C.BridgeGain = N(TEXT("bridge.gain"), C.BridgeGain);
			C.VisemeGain = N(TEXT("bridge.visemeGain"), C.VisemeGain);
			if (const TSharedPtr<FJsonObject> Vs = BRData::Obj(J, TEXT("bridge.visemes")))
			{
				for (int32 v = 0; v < 15; ++v)
				{
					const TSharedPtr<FJsonObject> One = BRData::Obj(Vs, GVisemeKey[v]);
					if (!One.IsValid())
					{
						continue;
					}
					C.Visemes[v].Reset();
					for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : One->Values)
					{
						const int32 U = ARKitIndex(KV.Key);
						if (U != INDEX_NONE && KV.Value.IsValid())
						{
							C.Visemes[v].Add(TPair<int32, float>(U, static_cast<float>(KV.Value->AsNumber())));
						}
					}
				}
			}
			C.bGaze = BRData::Bool(J, TEXT("gaze.enabled"), C.bGaze);
			C.EyeBoneL = FName(*BRData::Str(J, TEXT("gaze.eyeBoneL"), C.EyeBoneL.ToString()));
			C.EyeBoneR = FName(*BRData::Str(J, TEXT("gaze.eyeBoneR"), C.EyeBoneR.ToString()));
			C.MaxYawDeg = N(TEXT("gaze.maxYawDeg"), C.MaxYawDeg);
			C.MaxUpDeg = N(TEXT("gaze.maxUpDeg"), C.MaxUpDeg);
			C.MaxDownDeg = N(TEXT("gaze.maxDownDeg"), C.MaxDownDeg);
			C.DefaultFixCm = N(TEXT("gaze.defaultFixCm"), C.DefaultFixCm);
			C.MatchDeg = N(TEXT("gaze.matchDeg"), C.MatchDeg);
			if (const TSharedPtr<FJsonObject> Gc = BRData::Obj(J, TEXT("gaze.controls")))
			{
				C.EyeCtrls.Reset();
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : Gc->Values)
				{
					// W12 SWEEP: skip "_src" (a string) BEFORE AsObject(): AsObject() on a string logged "LogJson: Error: Json Value
					// of type 'String' used as a 'Object'" at every config (re)load (first human spawn + every BRData reload)
					if (!KV.Value.IsValid() || KV.Value->Type != EJson::Object || KV.Key.StartsWith(TEXT("_")))
					{
						continue;
					}
					const TSharedPtr<FJsonObject> O = KV.Value->AsObject();
					if (!O.IsValid())
					{
						continue;
					}
					FEyeCtrl E;
					E.Ctrl = FName(*KV.Key);
					E.Eye = static_cast<int32>(BRData::Num(O, TEXT("eye"), KV.Key.EndsWith(TEXT("R")) ? 1.0 : 0.0));
					E.YawPerUnit = static_cast<float>(BRData::Num(O, TEXT("yaw"), 0.0));
					E.PitchPerUnit = static_cast<float>(BRData::Num(O, TEXT("pitch"), 0.0));
					C.EyeCtrls.Add(E);
				}
			}
			if (const TSharedPtr<FJsonObject> Sp = BRData::Obj(J, TEXT("materials.slotPatterns")))
			{
				// {"hair": ["lash", ...], "mouth": [...], "eyes": [...], "skin": [...]}: checked in that order
				C.SlotPatterns.Reset();
				const TPair<const TCHAR*, EBRMHMat> Order[] = {{TEXT("hair"), EBRMHMat::Hair}, {TEXT("mouth"), EBRMHMat::Mouth},
				                                               {TEXT("eyes"), EBRMHMat::Eyes}, {TEXT("skin"), EBRMHMat::Skin}};
				for (const TPair<const TCHAR*, EBRMHMat>& G : Order)
				{
					const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
					if (Sp->TryGetArrayField(G.Key, A) && A)
					{
						for (const TSharedPtr<FJsonValue>& V : *A)
						{
							if (V.IsValid())
							{
								C.SlotPatterns.Add(TPair<FString, EBRMHMat>(V->AsString().ToLower(), G.Value));
							}
						}
					}
				}
			}
			C.bSeverHide = BRData::Bool(J, TEXT("sever.hideOnNeckSever"), C.bSeverHide);
			C.AlignDefault = BRData::Str(J, TEXT("align.default"), C.AlignDefault);
			if (const TSharedPtr<FJsonObject> Cc = BRData::Obj(J, TEXT("anim.constControls")))
			{
				for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : Cc->Values)
				{
					if (KV.Value.IsValid() && !KV.Key.StartsWith(TEXT("_")))
					{
						C.ConstControls.Add(FName(*KV.Key), static_cast<float>(KV.Value->AsNumber()));
					}
				}
			}
		}
		GCfg = MoveTemp(C);
		return GCfg;
	}

	/** ARKit-52 -> rig control mapping (sparse rows), shared by every face. */
	struct FMap
	{
		bool bTried = false;
		bool bLoaded = false;
		FString Source;
		TArray<FName> Ctrl;
		TMap<FName, int32> CtrlIndex;
		TArray<TArray<TPair<int32, float>>> Unit;   // 52 rows of (control index, value per unit)
	};
	static FMap GMap;

	static int32 AddCtrl(FMap& M, FName N)
	{
		if (const int32* I = M.CtrlIndex.Find(N))
		{
			return *I;
		}
		const int32 I = M.Ctrl.Add(N);
		M.CtrlIndex.Add(N, I);
		return I;
	}

	static const FMap& Map()
	{
		FMap& M = GMap;
		if (M.bTried)
		{
			return M;
		}
		M.bTried = true;
		M.Unit.SetNum(52);
		const FCfg& C = Cfg();
		// eye controls are always in the universe (the gaze solve writes them)
		for (const FEyeCtrl& E : C.EyeCtrls)
		{
			AddCtrl(M, E.Ctrl);
		}
		if (UPoseAsset* Pa = LoadObject<UPoseAsset>(nullptr, *C.ARKitPoseAsset))
		{
			const TArray<FName>& Poses = Pa->GetPoseFNames();
			const TArray<FName> Curves = Pa->GetCurveFNames();
			int32 Entries = 0;
			for (int32 p = 0; p < Poses.Num(); ++p)
			{
				const int32 U = ARKitIndex(Poses[p].ToString());
				if (U == INDEX_NONE)
				{
					continue;
				}
				const TArray<float>& Vals = Pa->GetCurveValues(p);   // additive asset: deltas from the base pose
				for (int32 c = 0; c < Curves.Num() && c < Vals.Num(); ++c)
				{
					const FString CN = Curves[c].ToString();
					if (FMath::Abs(Vals[c]) < 1e-4f || !CN.StartsWith(TEXT("CTRL_expressions"), ESearchCase::IgnoreCase))
					{
						continue;
					}
					M.Unit[U].Add(TPair<int32, float>(AddCtrl(M, Curves[c]), Vals[c]));
					++Entries;
				}
			}
			M.bLoaded = Entries > 0;
			M.Source = FString::Printf(TEXT("%s (%d poses, %d curves, %d entries, additive %d)"), *Pa->GetPathName(), Poses.Num(), Curves.Num(), Entries,
			                           Pa->IsValidAdditive() ? 1 : 0);
		}
		if (!M.bLoaded && C.ARKitFallback.IsValid())
		{
			int32 Entries = 0;
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : C.ARKitFallback->Values)
			{
				const int32 U = ARKitIndex(KV.Key);
				const TSharedPtr<FJsonObject> Row = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (U == INDEX_NONE || !Row.IsValid())
				{
					continue;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Ctl : Row->Values)
				{
					M.Unit[U].Add(TPair<int32, float>(AddCtrl(M, FName(*Ctl.Key)), static_cast<float>(Ctl.Value->AsNumber())));
					++Entries;
				}
			}
			M.bLoaded = Entries > 0;
			M.Source = FString::Printf(TEXT("mh_face.json arkit.fallbackMap (%d entries)"), Entries);
		}
		if (C.ARKitExtra.IsValid())
		{
			int32 Extra = 0;
			for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : C.ARKitExtra->Values)
			{
				const int32 U = ARKitIndex(KV.Key);
				const TSharedPtr<FJsonObject> Row = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
				if (U == INDEX_NONE || !Row.IsValid())
				{
					continue;
				}
				for (const TPair<FString, TSharedPtr<FJsonValue>>& Ctl : Row->Values)
				{
					M.Unit[U].Add(TPair<int32, float>(AddCtrl(M, FName(*Ctl.Key)), static_cast<float>(Ctl.Value->AsNumber())));
					++Extra;
				}
			}
			M.Source += FString::Printf(TEXT(" + %d extra entries (mh_face.json arkit.extra)"), Extra);
		}
		UE_LOG(LogBRMH, Log, TEXT("BRMH ARKit map: %s, %d controls"), M.bLoaded ? *M.Source : TEXT("MISSING (no pose asset, no fallback)"), M.Ctrl.Num());
		return M;
	}

	// cost / registry
	static int64 GUpdates = 0;
	static double GSeconds = 0.0;
	static int32 GActive = 0;
	static int32 GForce = -1;
	static int32 GLodOverride = -1;   // br.mh.LOD: forced face LOD for tests (-1 = by distance)   // br.mh.Enable: -1 = data (mh_faces.json), 0 = off, 1 = on even when the data says disabled
	static bool GNoFileLogged = false;

	// eye calibration (br.mh.EyeCal): a little state machine run by the calibrating component's tick
	struct FEyeCal
	{
		TWeakObjectPtr<UBRMHFaceComponent> Who;
		int32 Step = -1;      // control index being measured
		int32 Frames = 0;
		TArray<FVector2D> Result;   // per FCfg::EyeCtrls entry: (yaw, pitch) deg at 1.0
		TArray<float> Saved;
	};
	static FEyeCal GCal;
	static TArray<FVector2D> GCalApplied;   // measured values in use (overrides the config until the next reload)

	static FVector CameraLocation(UWorld* W, bool* bOutHas = nullptr)
	{
		APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		if (PC && PC->PlayerCameraManager)
		{
			if (bOutHas)
			{
				*bOutHas = true;
			}
			return PC->PlayerCameraManager->GetCameraLocation();
		}
		if (bOutHas)
		{
			*bOutHas = false;
		}
		return FVector::ZeroVector;
	}

	static TSharedPtr<FJsonObject> FacesFile()
	{
		return BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_faces.json"));
	}

	static UClass* GroomComponentClass()
	{
		static TWeakObjectPtr<UClass> Cls;
		if (!Cls.IsValid())
		{
			Cls = FindObject<UClass>(nullptr, TEXT("/Script/HairStrandsCore.GroomComponent"));
		}
		return Cls.Get();
	}

	static bool SetObjectProperty(UObject* O, const TCHAR* Name, UObject* V)
	{
		FObjectPropertyBase* P = O ? FindFProperty<FObjectPropertyBase>(O->GetClass(), Name) : nullptr;
		if (!P)
		{
			return false;
		}
		P->SetObjectPropertyValue_InContainer(O, V);
		return true;
	}

	static bool SetBoolProperty(UObject* O, const TCHAR* Name, bool bV)
	{
		FBoolProperty* P = O ? FindFProperty<FBoolProperty>(O->GetClass(), Name) : nullptr;
		if (!P)
		{
			return false;
		}
		P->SetPropertyValue_InContainer(O, bV);
		return true;
	}

	// ── W13 HAIR: groom LOD tables, groom copies, the scope view ──────────────────────────────────────────────────────
	// A groom asset's LOD table read by reflection (the module does not link HairStrandsCore): per group and LOD the screen size,
	// geometry type (0 strands, 1 cards, 2 meshes), visibility and whether that LOD has geometry (strands always; cards / meshes:
	// a source description with a mesh for that group + LOD, the same test GroomManager's SelectValidLOD makes on the built data).
	struct FHairLodTable
	{
		TArray<TArray<float>> Sizes;
		TArray<TArray<uint8>> Types;
		TArray<TArray<uint8>> Has;
		TArray<TArray<uint8>> Vis;
		bool bAuto = false;   // LOD mode Auto (curve count follows screen coverage)
		bool bRead = false;
	};
	static TMap<TWeakObjectPtr<UObject>, TSharedPtr<FHairLodTable>> GHairTables;

	static UObject* GroomAssetOf(const UPrimitiveComponent* P)
	{
		FObjectPropertyBase* AP = P ? FindFProperty<FObjectPropertyBase>(P->GetClass(), TEXT("GroomAsset")) : nullptr;
		return AP ? AP->GetObjectPropertyValue_InContainer(P) : nullptr;
	}

	static int64 HairEnumValue(const FProperty* TP, const void* Container)
	{
		if (const FEnumProperty* EP = CastField<FEnumProperty>(TP))
		{
			return EP->GetUnderlyingProperty()->GetSignedIntPropertyValue(EP->ContainerPtrToValuePtr<void>(Container));
		}
		if (const FByteProperty* BP = CastField<FByteProperty>(TP))
		{
			return BP->GetPropertyValue_InContainer(Container);
		}
		return 0;
	}

	static void HairSourceLods(UObject* A, const TCHAR* ArrayName, TSet<FIntPoint>& Out)
	{
		FArrayProperty* AP = FindFProperty<FArrayProperty>(A->GetClass(), ArrayName);
		FStructProperty* SP = AP ? CastField<FStructProperty>(AP->Inner) : nullptr;
		FIntProperty* GP = SP ? FindFProperty<FIntProperty>(SP->Struct, TEXT("GroupIndex")) : nullptr;
		FIntProperty* LP = SP ? FindFProperty<FIntProperty>(SP->Struct, TEXT("LODIndex")) : nullptr;
		FObjectPropertyBase* MP = SP ? FindFProperty<FObjectPropertyBase>(SP->Struct, TEXT("ImportedMesh")) : nullptr;
		if (!GP || !LP || !MP)
		{
			return;
		}
		FScriptArrayHelper H(AP, AP->ContainerPtrToValuePtr<void>(A));
		for (int32 i = 0; i < H.Num(); ++i)
		{
			const void* E = H.GetRawPtr(i);
			if (MP->GetObjectPropertyValue_InContainer(E))
			{
				Out.Add(FIntPoint(GP->GetPropertyValue_InContainer(E), LP->GetPropertyValue_InContainer(E)));
			}
		}
	}

	static TSharedPtr<const FHairLodTable> HairLodTable(UObject* A)
	{
		if (!A)
		{
			return nullptr;
		}
		if (const TSharedPtr<FHairLodTable>* F = GHairTables.Find(A))
		{
			return *F;
		}
		TSharedPtr<FHairLodTable> T = MakeShared<FHairLodTable>();
		GHairTables.Add(A, T);
		FArrayProperty* GPr = FindFProperty<FArrayProperty>(A->GetClass(), TEXT("HairGroupsLOD"));
		FStructProperty* GS = GPr ? CastField<FStructProperty>(GPr->Inner) : nullptr;
		FArrayProperty* LP = GS ? FindFProperty<FArrayProperty>(GS->Struct, TEXT("LODs")) : nullptr;
		FStructProperty* LS = LP ? CastField<FStructProperty>(LP->Inner) : nullptr;
		FFloatProperty* SP = LS ? FindFProperty<FFloatProperty>(LS->Struct, TEXT("ScreenSize")) : nullptr;
		FProperty* TP = LS ? FindFProperty<FProperty>(LS->Struct, TEXT("GeometryType")) : nullptr;
		FBoolProperty* VP = LS ? FindFProperty<FBoolProperty>(LS->Struct, TEXT("bVisible")) : nullptr;
		if (!SP || !TP)
		{
			return T;
		}
		TSet<FIntPoint> Cards, Meshes;
		HairSourceLods(A, TEXT("HairGroupsCards"), Cards);
		HairSourceLods(A, TEXT("HairGroupsMeshes"), Meshes);
		if (const FProperty* MP = FindFProperty<FProperty>(A->GetClass(), TEXT("LODMode")))
		{
			T->bAuto = HairEnumValue(MP, A) == 2;   // EGroomLODMode::Auto
		}
		FScriptArrayHelper GH(GPr, GPr->ContainerPtrToValuePtr<void>(A));
		for (int32 g = 0; g < GH.Num(); ++g)
		{
			FScriptArrayHelper LH(LP, LP->ContainerPtrToValuePtr<void>(GH.GetRawPtr(g)));
			TArray<float>& Sz = T->Sizes.AddDefaulted_GetRef();
			TArray<uint8>& Ty = T->Types.AddDefaulted_GetRef();
			TArray<uint8>& Hs = T->Has.AddDefaulted_GetRef();
			TArray<uint8>& Vs = T->Vis.AddDefaulted_GetRef();
			for (int32 i = 0; i < LH.Num(); ++i)
			{
				const void* L = LH.GetRawPtr(i);
				const uint8 Type = static_cast<uint8>(HairEnumValue(TP, L));
				Sz.Add(SP->GetPropertyValue_InContainer(L));
				Ty.Add(Type);
				Vs.Add(VP ? (VP->GetPropertyValue_InContainer(L) ? 1 : 0) : 1);
				Hs.Add(Type == 0 ? 1 : (Type == 1 ? (Cards.Contains(FIntPoint(g, i)) ? 1 : 0) : (Meshes.Contains(FIntPoint(g, i)) ? 1 : 0)));
			}
		}
		T->bRead = true;
		return T;
	}

	// "S S C- C C- M M- M": the LOD types of group G, '-' = no geometry, '.' = hidden
	static FString HairLodString(const FHairLodTable& T, int32 G)
	{
		FString S;
		for (int32 i = 0; T.Types.IsValidIndex(G) && i < T.Types[G].Num(); ++i)
		{
			S += i ? TEXT(" ") : TEXT("");
			S += T.Types[G][i] == 0 ? TEXT("S") : (T.Types[G][i] == 1 ? TEXT("C") : TEXT("M"));
			S += !T.Vis[G][i] ? TEXT(".") : (!T.Has[G][i] ? TEXT("-") : TEXT(""));
		}
		return S;
	}

	// once per asset per session: the LODs that would render nothing (the W9 bald bands); 0 lines = every LOD has geometry
	static void LogHairLodGaps(UObject* A)
	{
		static TSet<FString> GLogged;
		const TSharedPtr<const FHairLodTable> T = HairLodTable(A);
		if (!T || !T->bRead || GLogged.Contains(A->GetPathName()))
		{
			return;
		}
		GLogged.Add(A->GetPathName());
		FString Gaps;
		for (int32 g = 0; g < T->Types.Num(); ++g)
		{
			for (int32 i = 0; i < T->Types[g].Num(); ++i)
			{
				if (T->Vis[g][i] && !T->Has[g][i])
				{
					Gaps += FString::Printf(TEXT(" g%d.L%d"), g, i);
				}
			}
		}
		UE_LOG(LogBRMH, Log, TEXT("BRMH HAIR LODS %s: %s%s%s"), *A->GetName(), *HairLodString(*T, 0), T->bAuto ? TEXT(" (auto LOD)") : TEXT(""),
		       Gaps.IsEmpty() ? TEXT(" | every LOD has geometry") : *(TEXT(" | NO GEOMETRY at") + Gaps));
	}

	// "/Game/X/MH_X/Grooms/Name" -> "/Game/X/MH_X/<Dir>/Name"; empty when the copy does not exist (cached per path)
	static FString HairCopyPath(const FString& Path, const FString& Dir)
	{
		static TMap<FString, FString> GCache;
		if (Path.IsEmpty() || Dir.IsEmpty())
		{
			return FString();
		}
		const FString Key = Path + TEXT("|") + Dir;
		if (const FString* F = GCache.Find(Key))
		{
			return *F;
		}
		FString Out;
		int32 Slash = INDEX_NONE, Slash2 = INDEX_NONE;
		if (Path.FindLastChar(TEXT('/'), Slash) && Path.Left(Slash).FindLastChar(TEXT('/'), Slash2))
		{
			const FString Cand = Path.Left(Slash2 + 1) + Dir + Path.Mid(Slash);
			if (FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Cand)))
			{
				Out = Cand;
			}
		}
		GCache.Add(Key, Out);
		return Out;
	}

	// the scope's lens view (W12 SWEEP's capture: the eye's position, the aim direction, the scope's true FOV)
	static bool HairScopeView(UWorld* W, FVector& OutEye, FVector& OutFwd, float& OutFovDeg)
	{
		APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		const ABRWeaponCharacter* Ch = PC ? Cast<ABRWeaponCharacter>(PC->GetPawn()) : nullptr;
		if (!Ch || !PC->PlayerCameraManager || !Ch->IsScopeLens())
		{
			return false;
		}
		OutEye = PC->PlayerCameraManager->GetCameraLocation();
		OutFwd = Ch->GetAimForward().GetSafeNormal();
		OutFovDeg = Ch->GetTrueFovDeg();
		return OutFovDeg > 0.01f && !OutFwd.IsNearlyZero();
	}

	// GroomManager.cpp GetHairInstanceLODIndex (5.8), no LOD bias
	static float HairLodIndexAt(const TArray<float>& S, float Size)
	{
		const int32 N = S.Num();
		float Out = 0.f;
		if (N > 1 && Size < S[0])
		{
			for (int32 i = 1; i < N; ++i)
			{
				if (Size >= S[i])
				{
					const float D = FMath::Abs(S[i - 1] - S[i]);
					const float T = D > 0.f ? FMath::Clamp(FMath::Abs(Size - S[i]) / D, 0.f, 1.f) : 0.f;
					Out = (i - 1) + (1.f - T);
					break;
				}
				if (i == N - 1)
				{
					Out = static_cast<float>(i);
				}
			}
		}
		return Out;
	}

	// ComputeBoundsScreenSize's multiple for a horizontal FOV on this viewport (0.5 * max(P[0][0], P[1][1]))
	static float HairScreenMultiple(float HFovDeg)
	{
		FVector2D Vp(16.f, 9.f);
		if (GEngine && GEngine->GameViewport)
		{
			GEngine->GameViewport->GetViewportSize(Vp);
		}
		const float Aspect = Vp.Y > 0.f ? static_cast<float>(Vp.X / Vp.Y) : 1.7778f;
		return 0.5f * FMath::Max(1.f, Aspect) / FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(HFovDeg, 0.5f, 170.f) * 0.5f));
	}

	/** Yaw / pitch (deg) of a direction in the head reference frame (component space of the reference pose: +Y forward,
	 *  +X the person's left, +Z up; the BR and MetaHuman skeletons share it). */
	static FVector2D DirToYawPitch(const FVector& D)
	{
		const double H = FMath::Sqrt(D.X * D.X + D.Y * D.Y);
		return FVector2D(FMath::RadiansToDegrees(FMath::Atan2(D.X, D.Y)), FMath::RadiansToDegrees(FMath::Atan2(D.Z, H)));
	}

	static FVector YawPitchToDir(const FVector2D& YP)
	{
		const double Y = FMath::DegreesToRadians(YP.X), P = FMath::DegreesToRadians(YP.Y);
		return FVector(FMath::Sin(Y) * FMath::Cos(P), FMath::Cos(Y) * FMath::Cos(P), FMath::Sin(P));
	}
}

// ── component ───────────────────────────────────────────────────────────────────────────────────────────────────────

UBRMHFaceComponent::UBRMHFaceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

const TArray<FName>& UBRMHFaceComponent::ARKitNames()
{
	static TArray<FName> N;
	if (N.Num() == 0)
	{
		for (int32 i = 0; i < 52; ++i)
		{
			N.Add(FName(BRMHFaceImpl::GARKitName[i]));
		}
	}
	return N;
}

void UBRMHFaceComponent::BeginPlay()
{
	Super::BeginPlay();
	ARKitIn.SetNumZeroed(52);
	Human = Cast<ABRHumanTarget>(GetOwner());
	if (!Human.IsValid())
	{
		SetComponentTickEnabled(false);
		return;
	}
	VariantId = Human->GetVariant();
	bBridge = BRMHFaceImpl::Cfg().bBridge;
	if (!TryActivate())
	{
		// no MetaHuman head for this human (data off / no entry / assets missing): no tick at all; br.mh.Enable 1 calls
		// SetMHEnabled -> TryActivate directly
		SetComponentTickEnabled(false);
	}
}

void UBRMHFaceComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (ABRHumanTarget* H = Human.Get())
	{
		H->OnSever.Remove(SeverHandle);
	}
	if (bCounted)
	{
		--BRMHFaceImpl::GActive;
		bCounted = false;
	}
	if (BRMHFaceImpl::GCal.Who.Get() == this)
	{
		BRMHFaceImpl::GCal = BRMHFaceImpl::FEyeCal();
	}
	Super::EndPlay(Reason);
}

FString UBRMHFaceComponent::PostProcessClassPath(const FString& Path)
{
	if (Path.IsEmpty() || Path.EndsWith(TEXT("_C"))) { return Path; }
	const FString Object = Path.Contains(TEXT(".")) ? Path : Path + TEXT(".") + FPaths::GetCleanFilename(Path);
	return Object + TEXT("_C");
}

bool UBRMHFaceComponent::TryActivate()
{
	using namespace BRMHFaceImpl;
	bTried = true;
	ABRHumanTarget* H = Human.Get();
	USkeletalMeshComponent* Body = H ? H->GetBody() : nullptr;
	const FCfg& C = Cfg();
	if (!H || !Body || !C.bEnabled || GForce == 0 || !bMHEnabled)
	{
		return false;
	}
	const TSharedPtr<FJsonObject> J = FacesFile();
	if (!J.IsValid())
	{
		if (!GNoFileLogged)
		{
			GNoFileLogged = true;
			UE_LOG(LogBRMH, Log, TEXT("BRMH: no Config/BRData/Human/mh_faces.json: MetaHuman heads off (old heads)"));
		}
		return false;
	}
	if (!BRData::Bool(J, TEXT("enabled"), false) && GForce != 1)
	{
		return false;
	}
	EntryKey = VariantId.ToString();
	TSharedPtr<FJsonObject> E = BRData::Obj(J, TEXT("variants.") + EntryKey);
	if (!E.IsValid() && BRData::Bool(J, TEXT("useTestForAll"), false))
	{
		EntryKey = TEXT("_test");
		E = BRData::Obj(J, TEXT("variants._test"));
	}
	if (!E.IsValid() || !BRData::Bool(E, TEXT("enabled"), true))
	{
		return false;
	}
	const FString FacePath = BRData::Str(E, TEXT("face"));
	USkeletalMesh* Mesh = FacePath.IsEmpty() ? nullptr : LoadObject<USkeletalMesh>(nullptr, *FacePath);
	if (!Mesh)
	{
		bFailedLogged = true;
		static TSet<FString> GMissing;   // log each missing face once per session (many humans share a variant)
		if (!GMissing.Contains(FacePath))
		{
			GMissing.Add(FacePath);
			UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: variant %s entry %s: face mesh '%s' missing -> old head stays (logged once per face path)"),
			       *H->GetName(), *VariantId.ToString(), *EntryKey, *FacePath);
		}
		return false;
	}
	// post-process AnimBP: the entry's, else the mesh's own, else the engine MetaHuman one (RigLogic)
	UClass* PPClass = nullptr;
	const FString PPPath = PostProcessClassPath(BRData::Str(E, TEXT("postProcessAnimBP")));
	if (!PPPath.IsEmpty())
	{
		PPClass = LoadClass<UAnimInstance>(nullptr, *PPPath);
		if (!PPClass)
		{
			UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: postProcessAnimBP '%s' not found (using the mesh's own / the default)"), *H->GetName(), *PPPath);
		}
	}
	if (!PPClass && !Mesh->GetPostProcessAnimBlueprint() && !C.PostProcessDefault.IsEmpty())
	{
		PPClass = LoadClass<UAnimInstance>(nullptr, *C.PostProcessDefault);
	}

	AActor* Owner = GetOwner();
	USkeletalMeshComponent* F = NewObject<USkeletalMeshComponent>(Owner, MakeUniqueObjectName(Owner, USkeletalMeshComponent::StaticClass(), TEXT("MHFace")));
	F->SetSkeletalMeshAsset(Mesh);
	F->SetupAttachment(Body);
	F->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	F->SetGenerateOverlapEvents(false);
	F->bCastDynamicShadow = true;
	F->CastShadow = true;
	F->bUseAttachParentBound = true;   // bounds follow the body (ragdoll moves the bones, not the component)
	F->VisibilityBasedAnimTickOption =
		C.bTickPoseOnlyWhenRendered ? EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered : EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones;
	F->bEnableUpdateRateOptimizations = false;
	F->PrimaryComponentTick.TickGroup = TG_PostPhysics;   // after the body's physics blend (ragdoll) of this frame
	F->SetAnimationMode(EAnimationMode::AnimationBlueprint);
	F->SetAnimInstanceClass(UBRMHFaceAnimInstance::StaticClass());
	if (PPClass)
	{
		F->SetOverridePostProcessAnimBP(PPClass, false);
	}
	F->RegisterComponent();
	Owner->AddInstanceComponent(F);
	UBRMHFaceAnimInstance* A = Cast<UBRMHFaceAnimInstance>(F->GetAnimInstance());
	if (!A)
	{
		UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: face anim instance not created -> old head stays"), *H->GetName());
		F->DestroyComponent();
		return false;
	}
	if (UAnimInstance* PP = F->GetPostProcessInstance())
	{
		SetBoolProperty(PP, TEXT("bUsingCopyPoseFromMesh"), C.bPPUsingCopyPose);
	}

	// alignment: "none" (the face was built on this body), a bone name (move the face's reference bone onto the body's),
	// or an explicit offset alignCm [x,y,z] (body reference component space)
	const FReferenceSkeleton& FR = Mesh->GetRefSkeleton();
	const FReferenceSkeleton& BRs = Body->GetSkinnedAsset()->GetRefSkeleton();
	AlignT = FVector::ZeroVector;
	// "alignBone" (MHGEN's key) or "align" (MHRIG's)
	const FString AlignMode = BRData::Str(E, TEXT("alignBone"), BRData::Str(E, TEXT("align"), C.AlignDefault));
	const TSharedPtr<FJsonValue> AlignCm = BRData::Get(E, TEXT("alignCm"));
	if (AlignCm.IsValid() && AlignCm->Type == EJson::Array)
	{
		AlignT = BRData::Vec(E, TEXT("alignCm"), FVector::ZeroVector);
	}
	else if (!AlignMode.IsEmpty() && AlignMode != TEXT("none"))
	{
		const int32 Fi = FR.FindBoneIndex(FName(*AlignMode));
		const int32 Bi = BRs.FindBoneIndex(FName(*AlignMode));
		if (Fi != INDEX_NONE && Bi != INDEX_NONE)
		{
			AlignT = FAnimationRuntime::GetComponentSpaceTransformRefPose(BRs, Bi).GetLocation() -
			         FAnimationRuntime::GetComponentSpaceTransformRefPose(FR, Fi).GetLocation();
		}
	}
	AlignCS = FTransform(AlignT);
	const int32 Mapped = A->SetSource(Body, AlignCS);
	EyeBoneL = FR.FindBoneIndex(C.EyeBoneL);
	EyeBoneR = FR.FindBoneIndex(C.EyeBoneR);
	HeadBoneFace = FR.FindBoneIndex(C.HeadBone);
	EyeRefL = EyeBoneL != INDEX_NONE ? FAnimationRuntime::GetComponentSpaceTransformRefPose(FR, EyeBoneL).GetLocation() + AlignT : FVector::ZeroVector;
	EyeRefR = EyeBoneR != INDEX_NONE ? FAnimationRuntime::GetComponentSpaceTransformRefPose(FR, EyeBoneR).GetLocation() + AlignT : FVector::ZeroVector;

	FaceMesh = F;
	FaceMeshRef = F;
	OldHead = H->FindSection(C.OldHeadSection);
	// old head slots to keep (its hair fits a face fitted to the old head): the entry's keepOldHeadSlots, else
	// mh_face.json oldHead.keepSlotsWithoutGrooms when the entry lists no groom
	OldKeepSlots.Reset();
	{
		const TArray<TSharedPtr<FJsonValue>>* Ks = nullptr;
		bool bHasGroom = false;
		const TArray<TSharedPtr<FJsonValue>>* Hs = nullptr;
		if (E->TryGetArrayField(TEXT("hair"), Hs) && Hs)
		{
			for (const TSharedPtr<FJsonValue>& V : *Hs)
			{
				const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
				bHasGroom |= O.IsValid() && (!BRData::Str(O, TEXT("groom")).IsEmpty() || !BRData::Str(O, TEXT("cards")).IsEmpty());
			}
		}
		if (E->TryGetArrayField(TEXT("keepOldHeadSlots"), Ks) && Ks)
		{
			for (const TSharedPtr<FJsonValue>& V : *Ks)
			{
				if (V.IsValid())
				{
					OldKeepSlots.Add(V->AsString().ToLower());
				}
			}
		}
		else if (!bHasGroom && AlignT.Size() < 1.0)
		{
			// only a face fitted to this body's head (MHGEN: alignment ~0) wears the old hair; an aligned stand-in (the
			// archetype _test face) has another skull shape and the old hair would cut through it
			OldKeepSlots = C.OldKeepNoGroom;
		}
	}
	HideOldHead(true);
	SetupMaterials();
	SetupHair();
	SeverHandle = H->OnSever.AddWeakLambda(this, [this](FName Joint, USkeletalMeshComponent* Part)
	{
		if (Joint == TEXT("neck") && BRMHFaceImpl::Cfg().bSeverHide && bActive && !bRetargeted)
		{
			// the neck bodies are terminated: the head bones would collapse to the component origin and take the face
			// along. Hidden on the next update unless GORE re-targets the face to the severed part (SetPoseSource) first.
			bSeverPending = true;
			SetComponentTickInterval(0.f);
		}
	});
	F->PrimaryComponentTick.AddPrerequisite(this, PrimaryComponentTick);
	Final.Reset();
	Derived.Reset();
	bNamesDirty = true;
	bActive = true;
	bHeadHidden = false;
	if (!bCounted)
	{
		++GActive;
		bCounted = true;
	}
	SetComponentTickEnabled(true);
	SetComponentTickInterval(0.f);
	PushControls();
	int32 Ng[4] = {0, 0, 0, 0};
	for (const uint8 G : MidGroup)
	{
		Ng[FMath::Min<int32>(G, 3)]++;
	}
	UE_LOG(LogBRMH, Log,
	       TEXT("BRMH %s: ACTIVE variant %s (entry %s) face %s: %d LODs, %d bones (%d mapped from the body), align %s (%.1f %.1f %.1f cm), pp %s, "
	            "eyes %d/%d, mats skin %d eyes %d mouth %d hair %d, hair comps %d, old head %s"),
	       *H->GetName(), *VariantId.ToString(), *EntryKey, *Mesh->GetName(), Mesh->GetLODNum(), FR.GetNum(), Mapped, *AlignMode, AlignT.X,
	       AlignT.Y, AlignT.Z, F->GetPostProcessInstance() ? *F->GetPostProcessInstance()->GetClass()->GetName() : TEXT("none"), EyeBoneL,
	       EyeBoneR, Ng[0], Ng[1], Ng[2], Ng[3], HairComps.Num(), OldHead.IsValid() ? *OldHead->GetName() : TEXT("none"));
	OnReady.Broadcast(this);
	return true;
}

void UBRMHFaceComponent::HideOldHead(bool bHide)
{
	USkeletalMeshComponent* Old = OldHead.Get();
	if (!Old || bHide == bOldHeadHidden)
	{
		return;
	}
	const BRMHFaceImpl::FCfg& C = BRMHFaceImpl::Cfg();
	// "sections": keep the old head's hair (or other kept slots) visible, hide every other section; the primitive keeps
	// rendering, so BRFace sees it as visible and keeps animating it
	if (bHide && OldKeepSlots.Num() > 0 && C.HideMode != TEXT("visibility"))
	{
		USkeletalMesh* Mesh = Old->GetSkeletalMeshAsset();
		FSkeletalMeshRenderData* Rd = Mesh ? Mesh->GetResourceForRendering() : nullptr;
		OldHiddenSections.Reset();
		int32 Kept = 0;
		if (Rd)
		{
			const TArray<FSkeletalMaterial>& Mats = Mesh->GetMaterials();
			for (int32 L = 0; L < Rd->LODRenderData.Num(); ++L)
			{
				const FSkeletalMeshLODInfo* Li = Mesh->GetLODInfo(L);
				const TArray<FSkelMeshRenderSection>& Secs = Rd->LODRenderData[L].RenderSections;
				for (int32 Si = 0; Si < Secs.Num(); ++Si)
				{
					int32 Mi = Secs[Si].MaterialIndex;
					if (Li && Li->LODMaterialMap.IsValidIndex(Si) && Li->LODMaterialMap[Si] != INDEX_NONE)
					{
						Mi = Li->LODMaterialMap[Si];
					}
					const FString Slot = Mats.IsValidIndex(Mi) ? Mats[Mi].MaterialSlotName.ToString().ToLower() : FString();
					bool bKeep = false;
					for (const FString& K : OldKeepSlots)
					{
						bKeep |= !K.IsEmpty() && Slot.Contains(K);
					}
					if (bKeep)
					{
						++Kept;
					}
					else
					{
						Old->ShowMaterialSection(Secs[Si].MaterialIndex, Si, false, L);
						OldHiddenSections.Add(FIntVector(Secs[Si].MaterialIndex, Si, L));
					}
				}
			}
		}
		if (Kept > 0)
		{
			bOldHeadHidden = true;
			return;
		}
		// nothing to keep on this head: undo and hide it completely
		for (const FIntVector& Hs : OldHiddenSections)
		{
			Old->ShowMaterialSection(Hs.X, Hs.Y, true, Hs.Z);
		}
		OldHiddenSections.Reset();
	}
	if (!bHide && OldHiddenSections.Num() > 0)
	{
		for (const FIntVector& Hs : OldHiddenSections)
		{
			Old->ShowMaterialSection(Hs.X, Hs.Y, true, Hs.Z);
		}
		OldHiddenSections.Reset();
		bOldHeadHidden = false;
		return;
	}
	if (C.HideMode == TEXT("visibility"))
	{
		// simple but BRFace then stops updating (it skips hidden heads): the bridge freezes
		Old->SetVisibility(!bHide, false);
	}
	else
	{
		// "renderflags": out of every pass, but still visible for IsVisible() / WasRecentlyRendered() (BRFace keeps ticking)
		if (bHide)
		{
			OldFlags.bMain = Old->bRenderInMainPass;
			OldFlags.bDepth = Old->bRenderInDepthPass;
			OldFlags.bShadow = Old->CastShadow;
			OldFlags.bRT = Old->bVisibleInRayTracing;
			OldFlags.bDF = Old->bAffectDistanceFieldLighting;
			OldFlags.bIndirect = Old->bAffectDynamicIndirectLighting;
			Old->SetRenderInMainPass(false);
			Old->SetRenderInDepthPass(false);
			Old->SetCastShadow(false);
			Old->SetVisibleInRayTracing(false);
			Old->SetAffectDistanceFieldLighting(false);
			Old->SetAffectDynamicIndirectLighting(false);
		}
		else
		{
			Old->SetRenderInMainPass(OldFlags.bMain);
			Old->SetRenderInDepthPass(OldFlags.bDepth);
			Old->SetCastShadow(OldFlags.bShadow);
			Old->SetVisibleInRayTracing(OldFlags.bRT);
			Old->SetAffectDistanceFieldLighting(OldFlags.bDF);
			Old->SetAffectDynamicIndirectLighting(OldFlags.bIndirect);
		}
		Old->MarkRenderStateDirty();
	}
	bOldHeadHidden = bHide;
}

void UBRMHFaceComponent::SetupMaterials()
{
	using namespace BRMHFaceImpl;
	USkeletalMeshComponent* F = FaceMesh.Get();
	if (!F)
	{
		return;
	}
	const FCfg& C = Cfg();
	const TSharedPtr<FJsonObject> J = FacesFile();
	const TSharedPtr<FJsonObject> E = BRData::Obj(J, TEXT("variants.") + EntryKey);
	// explicit groups from the entry ("materialSlots": {"skin": [...], "eyes": [...], "mouth": [...], "hair": [...]})
	TMap<FName, EBRMHMat> Explicit;
	if (const TSharedPtr<FJsonObject> Ms = BRData::Obj(E, TEXT("materialSlots")))
	{
		const TPair<const TCHAR*, EBRMHMat> Keys[] = {{TEXT("skin"), EBRMHMat::Skin}, {TEXT("eyes"), EBRMHMat::Eyes},
		                                              {TEXT("mouth"), EBRMHMat::Mouth}, {TEXT("hair"), EBRMHMat::Hair}};
		for (const TPair<const TCHAR*, EBRMHMat>& K : Keys)
		{
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (Ms->TryGetArrayField(K.Key, A) && A)
			{
				for (const TSharedPtr<FJsonValue>& V : *A)
				{
					if (V.IsValid())
					{
						Explicit.Add(FName(*V->AsString()), K.Value);
					}
				}
			}
		}
	}
	// MHGORE overrides (Config/BRData/Human/mh_skin.json): variants.<v>.materials.<slot>, else default.materials.<slot>
	const TSharedPtr<FJsonObject> Skin = BRData::LoadJsonFile(BRData::Root() / TEXT("Human") / TEXT("mh_skin.json"));
	TSharedPtr<FJsonObject> Over = BRData::Obj(Skin, FString::Printf(TEXT("variants.%s.materials"), *VariantId.ToString()));
	if (!Over.IsValid() && EntryKey != VariantId.ToString())
	{
		Over = BRData::Obj(Skin, FString::Printf(TEXT("variants.%s.materials"), *EntryKey));
	}
	if (!Over.IsValid())
	{
		// "default" applies to the face it names (MHGORE: the archetype stand-in), or to any face when it names none
		const FString DefFace = BRData::Str(Skin, TEXT("default.face"));
		const FString MyFace = F->GetSkinnedAsset() ? F->GetSkinnedAsset()->GetPathName() : FString();
		if (DefFace.IsEmpty() || MyFace.StartsWith(DefFace) || DefFace.StartsWith(MyFace.Left(MyFace.Find(TEXT(".")))))
		{
			Over = BRData::Obj(Skin, TEXT("default.materials"));
		}
	}
	int32 NOver = 0;
	if (Over.IsValid())
	{
		const TArray<FName> Slots = F->GetMaterialSlotNames();
		for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : Over->Values)
		{
			const FName Slot(*KV.Key);
			if (!Slots.Contains(Slot) || !KV.Value.IsValid())
			{
				continue;
			}
			if (UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *KV.Value->AsString()))
			{
				F->SetMaterialByName(Slot, M);
				++NOver;
			}
			else
			{
				UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: mh_skin.json material '%s' for slot %s missing (kept the face's own)"),
				       GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *KV.Value->AsString(), *KV.Key);
			}
		}
	}
	Mids.Reset();
	MidGroup.Reset();
	MidSlot.Reset();
	const TArray<FName> Slots = F->GetMaterialSlotNames();
	for (int32 i = 0; i < F->GetNumMaterials(); ++i)
	{
		const FName Slot = Slots.IsValidIndex(i) ? Slots[i] : NAME_None;
		EBRMHMat G = EBRMHMat::Skin;
		if (const EBRMHMat* X = Explicit.Find(Slot))
		{
			G = *X;
		}
		else
		{
			const FString Low = Slot.ToString().ToLower();
			for (const TPair<FString, EBRMHMat>& P : C.SlotPatterns)
			{
				if (Low.Contains(P.Key))
				{
					G = P.Value;
					break;
				}
			}
		}
		UMaterialInstanceDynamic* Mid = F->GetMaterial(i) ? F->CreateDynamicMaterialInstance(i) : nullptr;
		if (Mid)
		{
			Mids.Add(Mid);
			MidGroup.Add(static_cast<uint8>(G));
			MidSlot.Add(Slot);
		}
	}
	if (NOver > 0)
	{
		UE_LOG(LogBRMH, Log, TEXT("BRMH %s: %d mh_skin.json material overrides applied"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), NOver);
	}
}

void UBRMHFaceComponent::SetupHair()
{
	using namespace BRMHFaceImpl;
	USkeletalMeshComponent* F = FaceMesh.Get();
	AActor* Owner = GetOwner();
	if (!F || !Owner)
	{
		return;
	}
	const FCfg& C = Cfg();
	const TSharedPtr<FJsonObject> E = BRData::Obj(FacesFile(), TEXT("variants.") + EntryKey);
	const TArray<TSharedPtr<FJsonValue>>* Hair = nullptr;
	if (!E.IsValid() || !E->TryGetArrayField(TEXT("hair"), Hair) || !Hair)
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& HV : *Hair)
	{
		const TSharedPtr<FJsonObject> Hj = HV.IsValid() ? HV->AsObject() : nullptr;
		if (!Hj.IsValid())
		{
			continue;
		}
		const FString Slot = BRData::Str(Hj, TEXT("slot"), TEXT("hair"));
		FString GroomPath = BRData::Str(Hj, TEXT("groom"));
		FString BindPath = BRData::Str(Hj, TEXT("binding"));
		// W13 HAIR: the complete-LOD copy of this groom and its binding (both, or neither: a binding must reference its own groom)
		if (CVarBRMHHairGroomDir.GetValueOnGameThread() != 0 && !C.HairGroomDir.IsEmpty())
		{
			const FString G2 = HairCopyPath(GroomPath, C.HairGroomDir);
			const FString B2 = BindPath.IsEmpty() ? FString() : HairCopyPath(BindPath, C.HairGroomDir);
			if (!G2.IsEmpty() && (BindPath.IsEmpty() || !B2.IsEmpty()))
			{
				GroomPath = G2;
				BindPath = B2;
			}
		}
		const FString CardsPath = BRData::Str(Hj, TEXT("cards"));
		UObject* Groom = GroomPath.IsEmpty() ? nullptr : LoadObject<UObject>(nullptr, *GroomPath);
		UClass* GCls = GroomComponentClass();
		if (Groom && GCls)
		{
			UPrimitiveComponent* G = NewObject<UPrimitiveComponent>(Owner, GCls, MakeUniqueObjectName(Owner, GCls, *(TEXT("MHGroom_") + Slot)));
			SetObjectProperty(G, TEXT("GroomAsset"), Groom);
			if (UObject* Bind = BindPath.IsEmpty() ? nullptr : LoadObject<UObject>(nullptr, *BindPath))
			{
				SetObjectProperty(G, TEXT("BindingAsset"), Bind);
			}
			G->SetupAttachment(F);
			G->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			G->RegisterComponent();
			Owner->AddInstanceComponent(G);
			HairComps.Add(G);
			HairCardsLod.Add(static_cast<int32>(BRData::Num(Hj, TEXT("cardsLod"), C.DefaultCardsLod)));
			HairIsCards.Add(0);
			LogHairLodGaps(Groom);   // W13 HAIR
		}
		else if (!GroomPath.IsEmpty())
		{
			UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: groom '%s' (%s) %s"), *Owner->GetName(), *GroomPath, *Slot,
			       GCls ? TEXT("missing") : TEXT("skipped: HairStrands plugin not loaded"));
		}
		if (!CardsPath.IsEmpty())
		{
			UObject* Cards = LoadObject<UObject>(nullptr, *CardsPath);
			UPrimitiveComponent* Pc = nullptr;
			if (USkeletalMesh* Sk = Cast<USkeletalMesh>(Cards))
			{
				USkeletalMeshComponent* S = NewObject<USkeletalMeshComponent>(Owner, MakeUniqueObjectName(Owner, USkeletalMeshComponent::StaticClass(),
				                                                                                            *(TEXT("MHCards_") + Slot)));
				S->SetSkeletalMeshAsset(Sk);
				S->SetupAttachment(F);
				S->SetLeaderPoseComponent(F);
				Pc = S;
			}
			else if (UStaticMesh* Sm = Cast<UStaticMesh>(Cards))
			{
				UStaticMeshComponent* S = NewObject<UStaticMeshComponent>(Owner, MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(),
				                                                                                        *(TEXT("MHCards_") + Slot)));
				S->SetStaticMesh(Sm);
				S->SetupAttachment(F, C.HeadBone);
				Pc = S;
			}
			if (Pc)
			{
				Pc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Pc->RegisterComponent();
				Owner->AddInstanceComponent(Pc);
				HairComps.Add(Pc);
				HairCardsLod.Add(-1);
				HairIsCards.Add(1);
			}
			else
			{
				UE_LOG(LogBRMH, Warning, TEXT("BRMH %s: hair cards '%s' missing"), *Owner->GetName(), *CardsPath);
			}
		}
	}
	// hair MIDs (group Hair)
	for (UPrimitiveComponent* P : HairComps)
	{
		// W13 HAIR: per-groom overrides for the helmet material (groom LOD 5-7 meshes), mh_face.json hair.helmetParams.<groom name>
		UObject* GroomA = GroomAssetOf(P);
		const TSharedPtr<FJsonObject>* HelmetP = nullptr;
		if (CVarBRMHHairHelmet.GetValueOnGameThread() != 0 && GroomA && C.HairHelmetParams.IsValid())
		{
			C.HairHelmetParams->TryGetObjectField(GroomA->GetName(), HelmetP);
		}
		for (int32 i = 0; P && i < P->GetNumMaterials(); ++i)
		{
			if (UMaterialInstanceDynamic* Mid = P->GetMaterial(i) ? P->CreateDynamicMaterialInstance(i) : nullptr)
			{
				Mids.Add(Mid);
				MidGroup.Add(static_cast<uint8>(EBRMHMat::Hair));
				MidSlot.Add(P->GetFName());
				if (HelmetP && HelmetP->IsValid() && Mid->Parent && Mid->Parent->GetName().Contains(TEXT("Helmet")))
				{
					int32 Nset = 0;
					for (const TPair<FString, TSharedPtr<FJsonValue>>& Kv : (*HelmetP)->Values)
					{
						const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
						double V = 0.0;
						if (Kv.Key.StartsWith(TEXT("_")) || !Kv.Value.IsValid())
						{
							continue;
						}
						if (Kv.Value->TryGetArray(Arr) && Arr && Arr->Num() >= 3)
						{
							Mid->SetVectorParameterValue(FName(*Kv.Key), FLinearColor((*Arr)[0]->AsNumber(), (*Arr)[1]->AsNumber(), (*Arr)[2]->AsNumber(),
							                                                          Arr->Num() > 3 ? (*Arr)[3]->AsNumber() : 1.0));
							++Nset;
						}
						else if (Kv.Value->TryGetNumber(V))
						{
							Mid->SetScalarParameterValue(FName(*Kv.Key), static_cast<float>(V));
							++Nset;
						}
					}
					UE_LOG(LogBRMH, Log, TEXT("BRMH %s: %d helmet material override(s) on %s (%s)"), *Owner->GetName(), Nset, *GroomA->GetName(), *Mid->Parent->GetName());
				}
			}
		}
	}
	HairMode = -1;
}

void UBRMHFaceComponent::DeactivateMH(bool bRestoreOldHead)
{
	if (USkeletalMeshComponent* F = FaceMesh.Get())
	{
		F->SetVisibility(false, true);
	}
	for (UPrimitiveComponent* P : HairComps)
	{
		if (P)
		{
			P->SetVisibility(false, true);
		}
	}
	if (bRestoreOldHead)
	{
		HideOldHead(false);
	}
	if (bCounted)
	{
		--BRMHFaceImpl::GActive;
		bCounted = false;
	}
	bActive = false;
	SetComponentTickEnabled(false);
}

void UBRMHFaceComponent::SetMHEnabled(bool bOn)
{
	bMHEnabled = bOn;
	if (!bOn)
	{
		if (bActive)
		{
			DeactivateMH(true);
			UE_LOG(LogBRMH, Log, TEXT("BRMH %s: MetaHuman head OFF (old head back)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
		}
		return;
	}
	if (bActive)
	{
		return;
	}
	if (FaceMesh.IsValid())
	{
		// re-show the existing face
		FaceMesh->SetVisibility(!bHeadHidden, true);
		for (UPrimitiveComponent* P : HairComps)
		{
			if (P)
			{
				P->SetVisibility(!bHeadHidden && !P->ComponentHasTag(FName(TEXT("BRGoreHidden"))), true);   // W11 FLOAT: not hair a severed head took
			}
		}
		HideOldHead(true);
		bActive = true;
		if (!bCounted)
		{
			++BRMHFaceImpl::GActive;
			bCounted = true;
		}
		HairMode = -1;
		UE_LOG(LogBRMH, Log, TEXT("BRMH %s: MetaHuman head ON"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
		SetComponentTickEnabled(true);
		SetComponentTickInterval(0.f);
		return;
	}
	TryActivate();
}

void UBRMHFaceComponent::LinkLate()
{
	ABRHumanTarget* H = Human.Get();
	if (!H)
	{
		return;
	}
	UBRFaceComponent* Bf = H->FindComponentByClass<UBRFaceComponent>();
	BRFace = Bf;
	Brain = H->FindComponentByClass<UBRHumanBrainComponent>();
	if (Bf)
	{
		// BRFace's morph weights of this frame first
		PrimaryComponentTick.AddPrerequisite(Bf, Bf->PrimaryComponentTick);
	}
	UE_LOG(LogBRMH, Log, TEXT("BRMH %s: links brface %d (rig %d) brain %d, bridge %d"), *H->GetName(), Bf ? 1 : 0, Bf && Bf->HasFaceRig() ? 1 : 0,
	       Brain.IsValid() ? 1 : 0, bBridge ? 1 : 0);
}

UBRMHFaceAnimInstance* UBRMHFaceComponent::GetFaceAnim() const
{
	const USkeletalMeshComponent* F = FaceMesh.Get();
	return F ? Cast<UBRMHFaceAnimInstance>(F->GetAnimInstance()) : nullptr;
}

void UBRMHFaceComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	using namespace BRMHFaceImpl;
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!bActive)
	{
		return;
	}
	USkeletalMeshComponent* F = FaceMesh.Get();
	if (!F)
	{
		bActive = false;
		return;
	}
	if (!bLateLinked)
	{
		bLateLinked = true;
		LinkLate();
	}
	if (bDumpCurves)
	{
		// here (TG_PrePhysics) the face's evaluation of the last frame is complete and this frame's has not started
		bDumpCurves = false;
		if (const UAnimInstance* Ai = F->GetAnimInstance())
		{
			const TCHAR* Kinds[3] = {TEXT("attr"), TEXT("material"), TEXT("morph")};
			const EAnimCurveType Types[3] = {EAnimCurveType::AttributeCurve, EAnimCurveType::MaterialCurve, EAnimCurveType::MorphTargetCurve};
			for (int32 t = 0; t < 3; ++t)
			{
				TMap<FName, float> Copy;
				Ai->AppendAnimationCurveList(Types[t], Copy);
				int32 Nz = 0;
				FString S;
				for (const TPair<FName, float>& KV : Copy)
				{
					if (FMath::Abs(KV.Value) > 0.01f && (DumpFilter.IsEmpty() || KV.Key.ToString().Contains(DumpFilter)))
					{
						if (++Nz <= 24)
						{
							S += FString::Printf(TEXT(" %s=%.2f"), *KV.Key.ToString(), KV.Value);
						}
					}
				}
				UE_LOG(LogBRMH, Display, TEXT("BRMH CURVES %s final %s: %d curves, %d non-zero:%s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
				       Kinds[t], Copy.Num(), Nz, *S);
				if (t == 1)
				{
					// are the material curves on the face MIDs? (USkeletalMeshComponent applies them by parameter name)
					FString M;
					int32 Shown = 0;
					for (const TPair<FName, float>& KV : Copy)
					{
						if (FMath::Abs(KV.Value) <= 0.05f || Shown >= 4)
						{
							continue;
						}
						for (int32 i = 0; i < Mids.Num(); ++i)
						{
							float V = -1.f;
							if (Mids[i] && MidGroup[i] == static_cast<uint8>(EBRMHMat::Skin) && Mids[i]->GetScalarParameterValue(FMaterialParameterInfo(KV.Key), V))
							{
								M += FString::Printf(TEXT(" %s: curve %.2f mid[%s] %.2f;"), *KV.Key.ToString(), KV.Value, *MidSlot[i].ToString(), V);
								++Shown;
								break;
							}
						}
					}
					UE_LOG(LogBRMH, Display, TEXT("BRMH CURVES %s material params on skin MIDs:%s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"),
					       M.IsEmpty() ? TEXT(" none found") : *M);
				}
			}
		}
	}
	if (bSeverPending)
	{
		bSeverPending = false;
		if (!bRetargeted)
		{
			UE_LOG(LogBRMH, Log, TEXT("BRMH %s: neck severed -> MetaHuman head hidden (mh_face.json sever.hideOnNeckSever; GORE did not re-target it)"),
			       GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
			SetHeadHidden(true);
		}
	}
	const double T0 = FPlatformTime::Seconds();
	UWorld* W = GetWorld();
	bool bHasCam = false;
	const FVector Cam = CameraLocation(W, &bHasCam);
	FVector HeadW = F->GetComponentLocation();
	if (HeadBoneFace != INDEX_NONE)
	{
		HeadW = F->GetBoneTransform(HeadBoneFace).GetLocation();
	}
	// screen-size equivalent distance: a scoped / zoomed view (narrow FOV) shows a far face as large as a near one
	float FovScale = 1.f;
	if (bHasCam)
	{
		const APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
		const float Fov = PC && PC->PlayerCameraManager ? PC->PlayerCameraManager->GetFOVAngle() : 90.f;
		FovScale = FMath::Clamp(FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Fov, 5.f, 170.f) * 0.5f)), 0.02f, 4.f);   // tan(45) = 1
	}
	float DistM = bHasCam ? static_cast<float>(FVector::Dist(Cam, HeadW)) * 0.01f * FovScale : 0.f;
	// The scope can be a separate render view. Its apparent distance
	// must drive facial detail, wrinkle maps and pose updates as well as hair.
	bool bInScope = false;
	if (CVarBRMHHairScope.GetValueOnGameThread() != 0)
	{
		FVector SEye, SFwd;
		float SFov = 0.f;
		if (HairScopeView(GetWorld(), SEye, SFwd, SFov))
		{
			const FVector D = HeadW - SEye;
			const double Dist = FMath::Max(1.0, D.Size());
			const double AngDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(D / Dist, SFwd), -1.0, 1.0)));
			if (AngDeg <= SFov * 0.5 + Cfg().HairScopeMarginDeg + FMath::RadiansToDegrees(FMath::Atan2(30.0, Dist)))
			{
				bInScope = true;
				DistM = FMath::Min(DistM, static_cast<float>(Dist * 0.01 * FMath::Tan(FMath::DegreesToRadians(SFov * 0.5))));
			}
		}
	}
	LastDistM = DistM;
	const bool bRendered = bInScope || !bHasCam || F->WasRecentlyRendered(0.3f);
	UpdateLodAndRate(DistM, bRendered);

	// eye calibration in progress on this face: it owns the eye controls
	if (GCal.Who.Get() == this)
	{
		const TArray<FEyeCtrl>& Ec = Cfg().EyeCtrls;
		const FMap& M = Map();
		if (GCal.Step < 0)
		{
			GCal.Step = 0;
			GCal.Frames = 0;
			GCal.Result.Init(FVector2D::ZeroVector, Ec.Num());
		}
		if (GCal.Step < Ec.Num())
		{
			for (int32 k = 0; k < Ec.Num(); ++k)
			{
				if (const int32* Ci = M.CtrlIndex.Find(Ec[k].Ctrl))
				{
					if (Derived.IsValidIndex(*Ci))
					{
						Derived[*Ci] = k == GCal.Step ? 1.f : 0.f;
					}
				}
			}
			if (++GCal.Frames > 6)
			{
				GCal.Result[GCal.Step] = MeasureEyeDeg(Ec[GCal.Step].Eye);
				++GCal.Step;
				GCal.Frames = 0;
			}
			PushControls();
			return;
		}
		FString S;
		GCalApplied = GCal.Result;
		for (int32 k = 0; k < Ec.Num(); ++k)
		{
			S += FString::Printf(TEXT(" \"%s\": {\"eye\": %d, \"yaw\": %.2f, \"pitch\": %.2f},"), *Ec[k].Ctrl.ToString(), Ec[k].Eye, GCal.Result[k].X,
			                     GCal.Result[k].Y);
		}
		UE_LOG(LogBRMH, Display, TEXT("BRMH EYECAL %s:%s"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *S);
		GCal = FEyeCal();
	}

	if (!bHeadHidden && bEvalOn)
	{
		if (bBridge && !bExternal)
		{
			RunBridge();
		}
		else if (!bExternal && Cfg().bGaze && (!bGazeOn || bGazeFromBridge))
		{
			// bridge disabled by config and nobody else drives the eyes: fixate the brain's look target
			const UBRHumanBrainComponent* Br = Brain.Get();
			const FVector Lt = Br ? Br->GetLookTarget() : FVector::ZeroVector;
			GazePoint = Lt;
			bGazeOn = !Lt.IsNearlyZero();
			bGazeFromBridge = true;
		}
		PushControls();
	}
	GSeconds += FPlatformTime::Seconds() - T0;
	++GUpdates;
}

void UBRMHFaceComponent::UpdateLodAndRate(float DistM, bool bRendered)
{
	using namespace BRMHFaceImpl;
	const FCfg& C = Cfg();
	USkeletalMeshComponent* F = FaceMesh.Get();
	if (!F)
	{
		return;
	}
	// LOD by distance (with hysteresis); RigLogic follows the mesh LOD (FAnimNode_RigLogic: SetLOD(proxy LOD))
	const int32 NumLods = F->GetSkinnedAsset() ? F->GetSkinnedAsset()->GetLODNum() : 1;
	const TArray<float>* TabP = C.LodDistByCount.Find(NumLods);
	const TArray<float>& Tab = TabP ? *TabP : C.LodDistM;
	int32 Want = Tab.Num();
	for (int32 i = 0; i < Tab.Num(); ++i)
	{
		const float Edge = Tab[i] + (CurLod >= 0 && CurLod > i ? -C.LodHystM : C.LodHystM);
		if (DistM <= Edge)
		{
			Want = i;
			break;
		}
	}
	Want = FMath::Clamp(Want, FMath::Max(0, C.MinLod), FMath::Min(NumLods - 1, C.MaxLod));
	if (GLodOverride >= 0)
	{
		Want = FMath::Clamp(GLodOverride, 0, NumLods - 1);
	}
	if (Want != CurLod)
	{
		CurLod = Want;
		F->SetForcedLOD(Want + 1);
	}
	// RigLogic only within RigMaxM (beyond: neutral MetaHuman face, no post-process evaluation)
	// hysteresis: the post-process instance (RigLogic) is re-initialised on every switch
	const bool bEval = bEvalOn ? DistM <= C.RigMaxM : DistM <= C.RigMaxM - FMath::Max(1.f, C.LodHystM * 4.f);
	if (bEval != bEvalOn)
	{
		bEvalOn = bEval;
		F->SetDisablePostProcessBlueprint(!bEval);
	}
	const int32 Mode = DistM > C.HairMaxM ? 2 : (DistM > C.StrandsMaxM ? 1 : 0);
	if (Mode != HairMode && !bHeadHidden)
	{
		HairMode = Mode;
		bool bHasCards = false;
		for (int32 i = 0; i < HairComps.Num(); ++i)
		{
			bHasCards |= HairIsCards.IsValidIndex(i) && HairIsCards[i] != 0;
		}
		for (int32 i = 0; i < HairComps.Num(); ++i)
		{
			UPrimitiveComponent* P = HairComps[i];
			if (!P)
			{
				continue;
			}
			const bool bCards = HairIsCards.IsValidIndex(i) && HairIsCards[i] != 0;
			if (CVarBRMHGoreHairStay.GetValueOnGameThread() != 0 && P->ComponentHasTag(FName(TEXT("BRGoreHidden"))))
			{
				P->SetVisibility(false, true);   // W11 FLOAT: left with a severed head: never shown again on the body
				continue;
			}
			bool bVis = Mode != 2;
			if (bHasCards)
			{
				bVis = bVis && (bCards ? Mode == 1 : Mode == 0);
			}
			P->SetVisibility(bVis, true);
			if (!bCards)
			{
				if (ILODSyncInterface* L = Cast<ILODSyncInterface>(P))
				{
					const int32 CardsLod = HairCardsLod.IsValidIndex(i) ? HairCardsLod[i] : -1;
					L->SetForceRenderedLOD(Mode == 1 && CardsLod >= 0 ? CardsLod : -1);
				}
			}
		}
	}
	// update rate of the controls (the pose copy runs every rendered frame in the face's own tick)
	float Interval = 0.f;
	if (DistM > C.Rate15M)
	{
		Interval = 1.f / 8.f;
	}
	else if (DistM > C.Rate30M)
	{
		Interval = 1.f / 15.f;
	}
	else if (DistM > C.FullRateM)
	{
		Interval = 1.f / 30.f;
	}
	if (!bRendered)
	{
		Interval = FMath::Max(Interval, 1.f / FMath::Max(0.5f, C.HiddenHz));
	}
	if (GCal.Who.Get() == this)
	{
		Interval = 0.f;
	}
	if (!FMath::IsNearlyEqual(PrimaryComponentTick.TickInterval, Interval))
	{
		SetComponentTickInterval(Interval);
	}
}

void UBRMHFaceComponent::RunBridge()
{
	using namespace BRMHFaceImpl;
	const FCfg& C = Cfg();
	const UBRFaceComponent* Bf = BRFace.Get();
	if (!Bf || !Bf->HasFaceRig())
	{
		return;
	}
	if (Bf->IsDrivingMetaHuman())
	{
		// W9 MHEXPR's control-space driver owns this face (BRFaceMH): the bridge stays out
		MarkExternal(TEXT("BRFace (MHEXPR driver)"));
		return;
	}
	const TArray<FName>& Names = ARKitNames();
	float In[52];
	for (int32 u = 0; u < 52; ++u)
	{
		In[u] = C.BridgeSkip[u] ? 0.f : Bf->GetMorphWeight(Names[u]) * C.BridgeGain;
	}
	static TArray<FName> VisNames;
	if (VisNames.Num() == 0)
	{
		for (int32 v = 0; v < 15; ++v)
		{
			VisNames.Add(FName(GVisemeMorph[v]));
		}
	}
	for (int32 v = 1; v < 15 && v < C.Visemes.Num(); ++v)
	{
		const float Wv = Bf->GetMorphWeight(VisNames[v]) * C.VisemeGain;
		if (Wv <= 1e-3f)
		{
			continue;
		}
		for (const TPair<int32, float>& P : C.Visemes[v])
		{
			In[P.Key] += Wv * P.Value;
		}
	}
	for (int32 u = 0; u < 52; ++u)
	{
		ARKitIn[u] = FMath::Clamp(In[u], 0.f, 1.f);
	}
	// gaze: BRFace's cyclopean eye-in-head angles (saccades, scanning, aversion) -> a fixation point -> per-eye angles
	// from the MetaHuman eye joints (exact convergence on the look target instead of BRFace's morph calibration)
	if (C.bGaze)
	{
		ABRHumanTarget* H = Human.Get();
		FVector Center, Fwd;
		if (H && Bf->GetFaceFrame(Center, Fwd))
		{
			// BRFace's eye midpoint (GetFaceFrame centre = mid + (0, 1.5, -2.5) cm in the head reference frame)
			const FVector MidRef = H->WorldToRefPose(TEXT("head"), Center) - FVector(0.0, 1.5, -2.5);
			const FVector Dir = YawPitchToDir(Bf->GetEyeGazeDeg());
			// distance: the candidate (view camera, brain look target) that lies along the gaze, else the default
			double DistCm = C.DefaultFixCm;
			double BestDeg = C.MatchDeg;
			TArray<FVector, TInlineAllocator<2>> Cands;
			bool bHasCam = false;
			const FVector Cam = CameraLocation(GetWorld(), &bHasCam);
			if (bHasCam)
			{
				Cands.Add(Cam);
			}
			if (const UBRHumanBrainComponent* Br = Brain.Get())
			{
				if (!Br->GetLookTarget().IsNearlyZero())
				{
					Cands.Add(Br->GetLookTarget());
				}
			}
			for (const FVector& Cw : Cands)
			{
				const FVector D = H->WorldToRefPose(TEXT("head"), Cw) - MidRef;
				const double Ang = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(D.GetSafeNormal() | Dir, -1.0, 1.0)));
				if (Ang < BestDeg && D.Size() > 20.0)
				{
					BestDeg = Ang;
					DistCm = D.Size();
				}
			}
			GazePoint = H->RefPoseToWorld(TEXT("head"), MidRef + Dir * DistCm);
			bGazeOn = true;
			bGazeFromBridge = true;
		}
	}
}

void UBRMHFaceComponent::SolveGaze()
{
	using namespace BRMHFaceImpl;
	const FCfg& C = Cfg();
	const FMap& M = Map();
	ABRHumanTarget* H = Human.Get();
	if (!H || GazePoint.IsNearlyZero() || EyeBoneL == INDEX_NONE || EyeBoneR == INDEX_NONE)
	{
		return;
	}
	const FVector P = H->WorldToRefPose(TEXT("head"), GazePoint);
	FVector2D Ang[2] = {DirToYawPitch(P - EyeRefL), DirToYawPitch(P - EyeRefR)};
	for (FVector2D& A : Ang)
	{
		A.X = FMath::Clamp(A.X, -C.MaxYawDeg, C.MaxYawDeg);
		A.Y = FMath::Clamp(A.Y, -C.MaxDownDeg, C.MaxUpDeg);
	}
	GazeL = Ang[0];
	GazeR = Ang[1];
	for (int32 k = 0; k < C.EyeCtrls.Num(); ++k)
	{
		const FEyeCtrl& E = C.EyeCtrls[k];
		const int32* Ci = M.CtrlIndex.Find(E.Ctrl);
		if (!Ci || !Derived.IsValidIndex(*Ci))
		{
			continue;
		}
		FVector2D Per(E.YawPerUnit, E.PitchPerUnit);
		if (GCalApplied.IsValidIndex(k) && !GCalApplied[k].IsNearlyZero(0.5))
		{
			Per = GCalApplied[k];
		}
		const FVector2D& A = Ang[FMath::Clamp(E.Eye, 0, 1)];
		float V = 0.f;
		if (FMath::Abs(Per.X) > FMath::Abs(Per.Y) && FMath::Abs(Per.X) > 1.f && A.X * Per.X > 0.f)
		{
			V = A.X / Per.X;
		}
		else if (FMath::Abs(Per.Y) >= FMath::Abs(Per.X) && FMath::Abs(Per.Y) > 1.f && A.Y * Per.Y > 0.f)
		{
			V = A.Y / Per.Y;
		}
		Derived[*Ci] = FMath::Clamp(V, 0.f, 1.f);
	}
}

void UBRMHFaceComponent::PushControls()
{
	using namespace BRMHFaceImpl;
	const FMap& M = Map();
	const FCfg& C = Cfg();
	UBRMHFaceAnimInstance* A = GetFaceAnim();
	if (!A)
	{
		return;
	}
	const int32 Nm = M.Ctrl.Num();
	if (Derived.Num() != Nm)
	{
		Derived.Init(0.f, Nm);
	}
	const bool bCal = GCal.Who.Get() == this;
	if (!bCal)
	{
		FMemory::Memzero(Derived.GetData(), Nm * sizeof(float));
		for (int32 u = 0; u < 52 && u < M.Unit.Num(); ++u)
		{
			const float Wu = ARKitIn.IsValidIndex(u) ? ARKitIn[u] : 0.f;
			if (Wu <= 1e-4f)
			{
				continue;
			}
			for (const TPair<int32, float>& P : M.Unit[u])
			{
				Derived[P.Key] += Wu * P.Value;
			}
		}
		if (bGazeOn)
		{
			SolveGaze();
		}
	}
	if (bNamesDirty)
	{
		OutNames = M.Ctrl;
		for (const TPair<FName, float>& KV : Direct)
		{
			if (!M.CtrlIndex.Contains(KV.Key))
			{
				OutNames.Add(KV.Key);
			}
		}
		for (const TPair<FName, float>& KV : C.ConstControls)
		{
			if (!OutNames.Contains(KV.Key))
			{
				OutNames.Add(KV.Key);
			}
		}
		bNamesDirty = false;
	}
	OutValues.SetNumUninitialized(OutNames.Num());
	for (int32 i = 0; i < OutNames.Num(); ++i)
	{
		float V = i < Nm ? Derived[i] : 0.f;
		if (const float* D = Direct.Find(OutNames[i]))
		{
			V += *D;
		}
		if (const float* K = C.ConstControls.Find(OutNames[i]))
		{
			V = *K;
		}
		OutValues[i] = FMath::Clamp(V, 0.f, 1.f);
	}
	Final = OutValues;
	A->SetCurves(OutNames, OutValues);
}

void UBRMHFaceComponent::MarkExternal(const TCHAR* Who)
{
	if (!bExternal)
	{
		bExternal = true;
		if (bBridge)
		{
			UE_LOG(LogBRMH, Log, TEXT("BRMH %s: bridge off (%s drives the face now)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), Who);
		}
		if (bGazeFromBridge)
		{
			bGazeOn = false;
			GazePoint = FVector::ZeroVector;
			bGazeFromBridge = false;
		}
		// the bridge's ARKit inputs are dropped: the new driver starts from a neutral face
		for (float& V : ARKitIn)
		{
			V = 0.f;
		}
	}
}

void UBRMHFaceComponent::SetBridgeEnabled(bool bOn)
{
	bBridge = bOn;
	bExternal = !bOn;
	if (bOn)
	{
		UE_LOG(LogBRMH, Log, TEXT("BRMH %s: bridge on"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"));
	}
	else
	{
		for (float& V : ARKitIn)
		{
			V = 0.f;
		}
		if (bGazeFromBridge)
		{
			bGazeOn = false;
			GazePoint = FVector::ZeroVector;
			bGazeFromBridge = false;
		}
	}
}

// ── contract API ────────────────────────────────────────────────────────────────────────────────────────────────────

void UBRMHFaceComponent::GetHairComponents(TArray<UPrimitiveComponent*>& Out) const
{
	for (UPrimitiveComponent* P : HairComps)
	{
		if (P)
		{
			Out.Add(P);
		}
	}
}

void UBRMHFaceComponent::SetARKit(FName Unit, float Weight)
{
	MarkExternal(TEXT("SetARKit"));
	const int32 U = BRMHFaceImpl::ARKitIndex(Unit.ToString());
	if (U != INDEX_NONE)
	{
		if (ARKitIn.Num() != 52)
		{
			ARKitIn.SetNumZeroed(52);
		}
		ARKitIn[U] = FMath::Clamp(Weight, 0.f, 1.f);
	}
}

float UBRMHFaceComponent::GetARKit(FName Unit) const
{
	const int32 U = BRMHFaceImpl::ARKitIndex(Unit.ToString());
	return ARKitIn.IsValidIndex(U) ? ARKitIn[U] : 0.f;
}

void UBRMHFaceComponent::ClearARKit()
{
	for (float& V : ARKitIn)
	{
		V = 0.f;
	}
}

void UBRMHFaceComponent::SetControl(FName Curve, float Value)
{
	MarkExternal(TEXT("SetControl"));
	if (FMath::IsNearlyZero(Value))
	{
		if (Direct.Remove(Curve) > 0)
		{
			bNamesDirty = true;
		}
		return;
	}
	if (!Direct.Contains(Curve))
	{
		bNamesDirty = true;
	}
	Direct.Add(Curve, Value);
}

void UBRMHFaceComponent::SetControls(TConstArrayView<FName> Curves, TConstArrayView<float> Values)
{
	const int32 N = FMath::Min(Curves.Num(), Values.Num());
	for (int32 i = 0; i < N; ++i)
	{
		SetControl(Curves[i], Values[i]);
	}
}

bool UBRMHFaceComponent::SetPoseSource(USkeletalMeshComponent* NewSource)
{
	USkeletalMeshComponent* F = FaceMesh.Get();
	UBRMHFaceAnimInstance* A = GetFaceAnim();
	if (!F || !A || !NewSource || !NewSource->GetSkinnedAsset())
	{
		return false;
	}
	const int32 Mapped = A->SetSource(NewSource, AlignCS);
	F->AttachToComponent(NewSource, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	F->SetRelativeTransform(FTransform::Identity);
	bRetargeted = true;
	bSeverPending = false;
	if (Mapped > 0 && bHeadHidden)
	{
		SetHeadHidden(false);
	}
	UE_LOG(LogBRMH, Log, TEXT("BRMH %s: pose source -> %s (%d bones mapped)"), GetOwner() ? *GetOwner()->GetName() : TEXT("?"), *NewSource->GetName(), Mapped);
	return Mapped > 0;
}

void UBRMHFaceComponent::ClearControls()
{
	if (Direct.Num() > 0)
	{
		Direct.Reset();
		bNamesDirty = true;
	}
}

float UBRMHFaceComponent::GetControl(FName Curve) const
{
	for (int32 i = 0; i < OutNames.Num() && i < Final.Num(); ++i)
	{
		if (OutNames[i] == Curve)
		{
			return Final[i];
		}
	}
	return 0.f;
}

void UBRMHFaceComponent::GetControlNames(TArray<FName>& Out) const
{
	Out = OutNames;
}

void UBRMHFaceComponent::SetGazeWorld(const FVector& WorldPoint)
{
	MarkExternal(TEXT("SetGazeWorld"));
	GazePoint = WorldPoint;
	bGazeOn = !WorldPoint.IsNearlyZero();
	bGazeFromBridge = false;
}

bool UBRMHFaceComponent::GetEyeWorld(FVector& OutL, FVector& OutR) const
{
	const USkeletalMeshComponent* F = FaceMesh.Get();
	if (!bActive || !F || EyeBoneL == INDEX_NONE || EyeBoneR == INDEX_NONE)
	{
		return false;
	}
	OutL = F->GetBoneTransform(EyeBoneL).GetLocation();
	OutR = F->GetBoneTransform(EyeBoneR).GetLocation();
	return true;
}

void UBRMHFaceComponent::SetMaterialScalar(EBRMHMat Group, FName Param, float Value)
{
	for (int32 i = 0; i < Mids.Num(); ++i)
	{
		if (Mids[i] && (Group == EBRMHMat::All || MidGroup[i] == static_cast<uint8>(Group)))
		{
			Mids[i]->SetScalarParameterValue(Param, Value);
		}
	}
}

void UBRMHFaceComponent::SetMaterialVector(EBRMHMat Group, FName Param, const FLinearColor& Value)
{
	for (int32 i = 0; i < Mids.Num(); ++i)
	{
		if (Mids[i] && (Group == EBRMHMat::All || MidGroup[i] == static_cast<uint8>(Group)))
		{
			Mids[i]->SetVectorParameterValue(Param, Value);
		}
	}
}

void UBRMHFaceComponent::GetMaterials(EBRMHMat Group, TArray<UMaterialInstanceDynamic*>& Out) const
{
	for (int32 i = 0; i < Mids.Num(); ++i)
	{
		if (Mids[i] && (Group == EBRMHMat::All || MidGroup[i] == static_cast<uint8>(Group)))
		{
			Out.Add(Mids[i]);
		}
	}
}

void UBRMHFaceComponent::GetMaterialSlots(EBRMHMat Group, TArray<FName>& Out) const
{
	for (int32 i = 0; i < Mids.Num(); ++i)
	{
		if (Group == EBRMHMat::All || MidGroup[i] == static_cast<uint8>(Group))
		{
			Out.Add(MidSlot[i]);
		}
	}
}

void UBRMHFaceComponent::SetHeadHidden(bool bHidden)
{
	bHeadHidden = bHidden;
	if (USkeletalMeshComponent* F = FaceMesh.Get())
	{
		F->SetVisibility(!bHidden && bActive, false);
	}
	for (UPrimitiveComponent* P : HairComps)
	{
		if (P)
		{
			P->SetVisibility(!bHidden && bActive, true);
		}
	}
	HairMode = -1;
}

FVector2D UBRMHFaceComponent::MeasureEyeDeg(int32 Eye) const
{
	const USkeletalMeshComponent* Fm = FaceMesh.Get();
	const int32 Eb = Eye == 0 ? EyeBoneL : EyeBoneR;
	if (!Fm || !Fm->GetSkinnedAsset() || Eb == INDEX_NONE || HeadBoneFace == INDEX_NONE)
	{
		return FVector2D::ZeroVector;
	}
	const FReferenceSkeleton& R = Fm->GetSkinnedAsset()->GetRefSkeleton();
	const FTransform H0 = FAnimationRuntime::GetComponentSpaceTransformRefPose(R, HeadBoneFace);
	const FTransform E0 = FAnimationRuntime::GetComponentSpaceTransformRefPose(R, Eb);
	const FTransform Rel0 = E0.GetRelativeTransform(H0);
	const FTransform Rel = Fm->GetBoneTransform(Eb).GetRelativeTransform(Fm->GetBoneTransform(HeadBoneFace));
	const FQuat Delta = Rel.GetRotation() * Rel0.GetRotation().Inverse();
	const FVector FwdHb = H0.GetRotation().UnrotateVector(FVector(0, 1, 0));
	return BRMHFaceImpl::DirToYawPitch(H0.GetRotation().RotateVector(Delta.RotateVector(FwdHb)));
}

FVector2D UBRMHFaceComponent::GetGazeErrorDeg() const
{
	const ABRHumanTarget* H = Human.Get();
	if (!H || !bGazeOn || GazePoint.IsNearlyZero())
	{
		return FVector2D(-1.f, -1.f);
	}
	const FVector P = H->WorldToRefPose(TEXT("head"), GazePoint);
	FVector2D Out;
	for (int32 e = 0; e < 2; ++e)
	{
		const FVector Want = (P - (e == 0 ? EyeRefL : EyeRefR)).GetSafeNormal();
		const FVector Have = BRMHFaceImpl::YawPitchToDir(MeasureEyeDeg(e));
		const float Ang = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(static_cast<float>(Want | Have), -1.f, 1.f)));
		(e == 0 ? Out.X : Out.Y) = Ang;
	}
	return Out;
}

FString UBRMHFaceComponent::CalibrateEyes()
{
	if (!bActive || EyeBoneL == INDEX_NONE || EyeBoneR == INDEX_NONE)
	{
		return TEXT("not active / no eye joints");
	}
	BRMHFaceImpl::GCal = BRMHFaceImpl::FEyeCal();
	BRMHFaceImpl::GCal.Who = this;
	SetComponentTickInterval(0.f);
	return FString::Printf(TEXT("calibrating %d eye controls (~%d frames): see the BRMH EYECAL log line"), BRMHFaceImpl::Cfg().EyeCtrls.Num(),
	                       BRMHFaceImpl::Cfg().EyeCtrls.Num() * 7);
}

void UBRMHFaceComponent::GetCostStats(int64& OutUpdates, double& OutSeconds, int32& OutActive)
{
	OutUpdates = BRMHFaceImpl::GUpdates;
	OutSeconds = BRMHFaceImpl::GSeconds;
	OutActive = BRMHFaceImpl::GActive;
}

void UBRMHFaceComponent::ResetCostStats()
{
	BRMHFaceImpl::GUpdates = 0;
	BRMHFaceImpl::GSeconds = 0.0;
}

FString UBRMHFaceComponent::Describe() const
{
	const USkeletalMeshComponent* F = FaceMesh.Get();
	if (!F)
	{
		return FString::Printf(TEXT("mhface: inactive (variant %s%s)"), *VariantId.ToString(), bFailedLogged ? TEXT(", assets missing") : TEXT(""));
	}
	// top controls
	TArray<TPair<float, FName>> Top;
	for (int32 i = 0; i < OutNames.Num() && i < Final.Num(); ++i)
	{
		if (Final[i] > 0.02f)
		{
			Top.Add(TPair<float, FName>(Final[i], OutNames[i]));
		}
	}
	Top.Sort([](const TPair<float, FName>& A, const TPair<float, FName>& B) { return A.Key > B.Key; });
	FString TopS;
	for (int32 i = 0; i < Top.Num() && i < 6; ++i)
	{
		TopS += FString::Printf(TEXT(" %s=%.2f"), *Top[i].Value.ToString().Replace(TEXT("CTRL_expressions_"), TEXT("")), Top[i].Key);
	}
	const UAnimInstance* PP = F->GetPostProcessInstance();
	int32 BadRot = 0;
	for (const FTransform& T : F->GetComponentSpaceTransforms())
	{
		BadRot += T.IsRotationNormalized() ? 0 : 1;
	}
	const FVector2D GErr = GetGazeErrorDeg();
	const FVector2D ML = MeasureEyeDeg(0), MR = MeasureEyeDeg(1);
	return FString::Printf(TEXT("mhface: %s variant=%s entry=%s mesh=%s lod=%d(pred %d) dist=%.1fm(fov-scaled) rig=%d pp=%s bridge=%d ext=%d gaze=%d want L(%.1f,%.1f) "
	                            "R(%.1f,%.1f) eyes L(%.1f,%.1f) R(%.1f,%.1f) gazeErr L %.1f R %.1f deg ctrls=%d active>0.02=%d hidden=%d badRot=%d tick=%.3fs top:%s"),
	                       bActive ? TEXT("ACTIVE") : TEXT("off"), *VariantId.ToString(), *EntryKey,
	                       F->GetSkinnedAsset() ? *F->GetSkinnedAsset()->GetName() : TEXT("?"), CurLod, F->GetPredictedLODLevel(), LastDistM,
	                       bEvalOn ? 1 : 0, PP ? *PP->GetClass()->GetName() : TEXT("none"), bBridge ? 1 : 0, bExternal ? 1 : 0, bGazeOn ? 1 : 0, GazeL.X,
	                       GazeL.Y, GazeR.X, GazeR.Y, ML.X, ML.Y, MR.X, MR.Y, GErr.X, GErr.Y, OutNames.Num(), Top.Num(), bHeadHidden ? 1 : 0, BadRot, PrimaryComponentTick.TickInterval, *TopS);
}

// ── console ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace BRMHFaceImpl
{
	static FString ArgValue(const TArray<FString>& Args, const TCHAR* Key, const FString& Def)
	{
		const FString Pre = FString(Key) + TEXT("=");
		for (const FString& A : Args)
		{
			if (A.StartsWith(Pre))
			{
				return A.Mid(Pre.Len());
			}
		}
		return Def;
	}

	/** target=all|nearest|<i>|at:x,y (default: all); humans sorted by name like br.face.* */
	static TArray<UBRMHFaceComponent*> Faces(UWorld* W, const TArray<FString>& Args, bool bActiveOnly = true)
	{
		TArray<UBRMHFaceComponent*> Out;
		if (!W)
		{
			return Out;
		}
		const FString Sel = ArgValue(Args, TEXT("target"), TEXT("all"));
		TArray<ABRHumanTarget*> Hs;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			Hs.Add(*It);
		}
		Hs.Sort([](const ABRHumanTarget& A, const ABRHumanTarget& B) { return A.GetName() < B.GetName(); });
		if (Sel == TEXT("nearest") || Sel.StartsWith(TEXT("at:")))
		{
			FVector P = CameraLocation(W);
			if (Sel.StartsWith(TEXT("at:")))
			{
				TArray<FString> Parts;
				Sel.Mid(3).ParseIntoArray(Parts, TEXT(","));
				P = FVector(Parts.Num() > 0 ? FCString::Atof(*Parts[0]) : 0.f, Parts.Num() > 1 ? FCString::Atof(*Parts[1]) : 0.f, 0.f);
			}
			ABRHumanTarget* Best = nullptr;
			double BestD = 1e30;
			for (ABRHumanTarget* H : Hs)
			{
				FVector Q = H->GetActorLocation();
				if (Sel.StartsWith(TEXT("at:")))
				{
					Q.Z = 0.0;
				}
				const double D = FVector::DistSquared(Q, P);
				if (D < BestD)
				{
					BestD = D;
					Best = H;
				}
			}
			Hs.Reset();
			if (Best)
			{
				Hs.Add(Best);
			}
		}
		else if (Sel != TEXT("all"))
		{
			const int32 I = FCString::Atoi(*Sel);
			ABRHumanTarget* One = Hs.IsValidIndex(I) ? Hs[I] : nullptr;
			Hs.Reset();
			if (One)
			{
				Hs.Add(One);
			}
		}
		for (ABRHumanTarget* H : Hs)
		{
			if (UBRMHFaceComponent* C = H->FindComponentByClass<UBRMHFaceComponent>())
			{
				if (!bActiveOnly || C->IsActive())
				{
					Out.Add(C);
				}
			}
		}
		return Out;
	}

	static FAutoConsoleCommandWithWorldAndArgs GCmdStatus(TEXT("br.mh.Status"), TEXT("br.mh.Status [target=all|nearest|i|at:x,y]: one line per MetaHuman face"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const FMap& M = Map();
			int64 U = 0;
			double S = 0.0;
			int32 A = 0;
			UBRMHFaceComponent::GetCostStats(U, S, A);
			UE_LOG(LogBRMH, Display, TEXT("BRMH STATUS active %d, force %d, map %s (%d controls), cost %.1f us/update over %lld updates"), A, GForce,
			       M.bLoaded ? *M.Source : TEXT("MISSING"), M.Ctrl.Num(), U > 0 ? S * 1e6 / U : 0.0, U);
			for (UBRMHFaceComponent* C : Faces(W, Args, false))
			{
				UE_LOG(LogBRMH, Display, TEXT("BRMH %s: %s"), C->GetOwner() ? *C->GetOwner()->GetName() : TEXT("?"), *C->Describe());
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdARKit(TEXT("br.mh.ARKit"),
		TEXT("br.mh.ARKit <unit|clear> [w] [target=...]: set an ARKit-52 input (turns the bridge off on that face)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 1)
			{
				return;
			}
			const float V = Args.Num() > 1 && !Args[1].Contains(TEXT("=")) ? FCString::Atof(*Args[1]) : 1.f;
			for (UBRMHFaceComponent* C : Faces(W, Args))
			{
				if (Args[0] == TEXT("clear"))
				{
					C->SetBridgeEnabled(false);
					C->ClearARKit();
				}
				else
				{
					C->SetARKit(FName(*Args[0]), V);
				}
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdControl(TEXT("br.mh.Control"),
		TEXT("br.mh.Control <CTRL_expressions_... | short name | clear> [v] [target=...]: direct rig control (0 removes it)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 1)
			{
				return;
			}
			const float V = Args.Num() > 1 && !Args[1].Contains(TEXT("=")) ? FCString::Atof(*Args[1]) : 1.f;
			const FString N = Args[0].StartsWith(TEXT("CTRL_")) ? Args[0] : TEXT("CTRL_expressions_") + Args[0];
			for (UBRMHFaceComponent* C : Faces(W, Args))
			{
				if (Args[0] == TEXT("clear"))
				{
					C->ClearControls();
				}
				else
				{
					C->SetControl(FName(*N), V);
				}
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdBridge(TEXT("br.mh.Bridge"), TEXT("br.mh.Bridge <0|1> [target=...]: BRFace -> MetaHuman bridge"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const bool bOn = Args.Num() < 1 || Args[0] != TEXT("0");
			for (UBRMHFaceComponent* C : Faces(W, Args))
			{
				C->ClearControls();
				C->SetBridgeEnabled(bOn);
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdEnable(TEXT("br.mh.Enable"),
		TEXT("br.mh.Enable <0|1|data> [target=...]: runtime A/B (0 = old heads, 1 = MetaHuman heads even if mh_faces.json says disabled)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const FString V = Args.Num() > 0 ? Args[0] : FString(TEXT("1"));
			const bool bOn = V != TEXT("0");
			const bool bTargeted = !ArgValue(Args, TEXT("target"), TEXT("")).IsEmpty();
			if (!bTargeted)
			{
				GForce = V == TEXT("data") ? -1 : (bOn ? 1 : 0);
			}
			for (UBRMHFaceComponent* C : Faces(W, Args, false))
			{
				C->SetMHEnabled(bOn);
			}
			UE_LOG(LogBRMH, Display, TEXT("BRMH Enable %s (force %d)"), *V, GForce);
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdLook(TEXT("br.mh.Look"), TEXT("br.mh.Look <x y z | camera | clear> [target=...]: eyes fixate a point"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			FVector P = FVector::ZeroVector;
			if (Args.Num() >= 1 && Args[0] == TEXT("camera"))
			{
				P = CameraLocation(W);
			}
			else if (Args.Num() >= 3)
			{
				P = FVector(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2]));
			}
			for (UBRMHFaceComponent* C : Faces(W, Args))
			{
				if (P.IsNearlyZero())
				{
					C->SetBridgeEnabled(true);
				}
				else
				{
					C->SetGazeWorld(P);
				}
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdEyeCal(TEXT("br.mh.EyeCal"), TEXT("br.mh.EyeCal [target=0]: measure deg per unit of the eye controls"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			TArray<FString> A2 = Args;
			if (ArgValue(Args, TEXT("target"), TEXT("")).IsEmpty())
			{
				A2.Add(TEXT("target=nearest"));
			}
			const TArray<UBRMHFaceComponent*> Fs = Faces(W, A2);
			UE_LOG(LogBRMH, Display, TEXT("BRMH EyeCal: %s"), Fs.Num() > 0 ? *Fs[0]->CalibrateEyes() : TEXT("no active face"));
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdMat(TEXT("br.mh.Mat"),
		TEXT("br.mh.Mat <skin|eyes|mouth|hair|all> <param> <v | r g b [a]> [target=...]: set a material parameter on the face MIDs"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			if (Args.Num() < 3)
			{
				return;
			}
			const FString G = Args[0].ToLower();
			const EBRMHMat Grp = G == TEXT("eyes") ? EBRMHMat::Eyes : G == TEXT("mouth") ? EBRMHMat::Mouth : G == TEXT("hair") ? EBRMHMat::Hair
			                                                       : G == TEXT("all")   ? EBRMHMat::All
			                                                                            : EBRMHMat::Skin;
			int32 Nnum = 0;
			for (int32 i = 2; i < Args.Num() && !Args[i].Contains(TEXT("=")); ++i)
			{
				++Nnum;
			}
			for (UBRMHFaceComponent* C : Faces(W, Args))
			{
				if (Nnum >= 3)
				{
					C->SetMaterialVector(Grp, FName(*Args[1]), FLinearColor(FCString::Atof(*Args[2]), FCString::Atof(*Args[3]), FCString::Atof(*Args[4]),
					                                                         Nnum >= 4 ? FCString::Atof(*Args[5]) : 1.f));
				}
				else
				{
					C->SetMaterialScalar(Grp, FName(*Args[1]), FCString::Atof(*Args[2]));
				}
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdCurves(TEXT("br.mh.Curves"),
		TEXT("br.mh.Curves [filter] [target=nearest]: evaluated curves of the face (main + post-process / RigLogic output)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			TArray<FString> A2 = Args;
			if (ArgValue(Args, TEXT("target"), TEXT("")).IsEmpty())
			{
				A2.Add(TEXT("target=nearest"));
			}
			const FString Filter = Args.Num() > 0 && !Args[0].Contains(TEXT("=")) ? Args[0] : FString();
			for (UBRMHFaceComponent* C : Faces(W, A2))
			{
				C->RequestCurveDump(Filter);
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdDump(TEXT("br.mh.DumpARKit"), TEXT("br.mh.DumpARKit [path.json]: write the ARKit -> control map"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const FMap& M = Map();
			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetStringField(TEXT("_source"), M.Source);
			for (int32 u = 0; u < 52 && u < M.Unit.Num(); ++u)
			{
				TSharedRef<FJsonObject> Row = MakeShared<FJsonObject>();
				for (const TPair<int32, float>& P : M.Unit[u])
				{
					Row->SetNumberField(M.Ctrl[P.Key].ToString(), FMath::RoundToFloat(P.Value * 1000.f) / 1000.f);
				}
				Root->SetObjectField(GARKitName[u], Row);
			}
			FString Out;
			const TSharedRef<TJsonWriter<>> Wr = TJsonWriterFactory<>::Create(&Out);
			FJsonSerializer::Serialize(Root, Wr);
			const FString Path = Args.Num() > 0 ? Args[0] : FPaths::ProjectSavedDir() / TEXT("mh_arkit_map.json");
			FFileHelper::SaveStringToFile(Out, *Path);
			UE_LOG(LogBRMH, Display, TEXT("BRMH DumpARKit -> %s (%d controls)"), *Path, M.Ctrl.Num());
		}));

	/** Face frame of a MetaHuman face now: between the eyes, and the face's forward direction (world). */
	static bool MHFaceFrame(const UBRMHFaceComponent* C, FVector& OutCenter, FVector& OutFwd)
	{
		const USkeletalMeshComponent* F = C ? C->GetFaceMesh() : nullptr;
		FVector L, R;
		if (!F || !C->GetEyeWorld(L, R))
		{
			return false;
		}
		const int32 Hb = F->GetBoneIndex(TEXT("head"));
		if (Hb == INDEX_NONE)
		{
			return false;
		}
		const FTransform H0 = FAnimationRuntime::GetComponentSpaceTransformRefPose(F->GetSkinnedAsset()->GetRefSkeleton(), Hb);
		const FQuat HW = F->GetBoneTransform(Hb).GetRotation();
		OutFwd = HW.RotateVector(H0.GetRotation().UnrotateVector(FVector(0, 1, 0)));
		OutCenter = 0.5 * (L + R);
		return !OutFwd.IsNearlyZero();
	}

	static FAutoConsoleCommandWithWorldAndArgs GCmdCam(TEXT("br.mh.Cam"),
		TEXT("br.mh.Cam [target=nearest|i|at:x,y] [dist=80] [az=0] [dz=0] [fov=18] [look=0]: close-up camera on a MetaHuman face (framed on its eye joints); look=1 = SetGazeWorld(camera)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			TArray<FString> A2 = Args;
			if (ArgValue(Args, TEXT("target"), TEXT("")).IsEmpty())
			{
				A2.Add(TEXT("target=nearest"));
			}
			const TArray<UBRMHFaceComponent*> Fs = Faces(W, A2);
			UBRMHFaceComponent* C = Fs.Num() > 0 ? Fs[0] : nullptr;
			FVector Center, Fwd;
			if (!C || !GEngine || !MHFaceFrame(C, Center, Fwd))
			{
				UE_LOG(LogBRMH, Warning, TEXT("BRMH Cam: no active face"));
				return;
			}
			const float Dist = FCString::Atof(*ArgValue(Args, TEXT("dist"), TEXT("80")));
			const float Az = FCString::Atof(*ArgValue(Args, TEXT("az"), TEXT("0")));
			const float Dz = FCString::Atof(*ArgValue(Args, TEXT("dz"), TEXT("0")));
			const float Fov = FCString::Atof(*ArgValue(Args, TEXT("fov"), TEXT("18")));
			const FVector Dir = Fwd.GetSafeNormal2D().RotateAngleAxis(-Az, FVector::UpVector);
			const FVector Eye = Center + Dir * Dist + FVector(0, 0, Dz);
			const FRotator R = (Center - Eye).Rotation();
			UE_LOG(LogBRMH, Display, TEXT("BRMH Cam %s: eyes centre %s fwd %s -> camera %s"), C->GetOwner() ? *C->GetOwner()->GetName() : TEXT("?"),
			       *Center.ToCompactString(), *Fwd.ToCompactString(), *Eye.ToCompactString());
			GEngine->Exec(W, *FString::Printf(TEXT("br.human.Cam %.2f %.2f %.2f %.3f %.3f %.2f"), Eye.X, Eye.Y, Eye.Z, R.Pitch, R.Yaw, Fov));
			if (ArgValue(Args, TEXT("look"), TEXT("0")) != TEXT("0"))
			{
				C->SetGazeWorld(Eye);
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdPov(TEXT("br.mh.PovCam"),
		TEXT("br.mh.PovCam [target=nearest|i|at:x,y] [fov=8] [fwd=45]: a camera on the player's line of sight (current view point, moved fwd cm past the FP arms) aimed at a MetaHuman face: eye contact check"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			TArray<FString> A2 = Args;
			if (ArgValue(Args, TEXT("target"), TEXT("")).IsEmpty())
			{
				A2.Add(TEXT("target=nearest"));
			}
			const TArray<UBRMHFaceComponent*> Fs = Faces(W, A2);
			FVector Center, Fwd;
			bool bHas = false;
			const FVector Eye = CameraLocation(W, &bHas);
			if (Fs.Num() == 0 || !bHas || !GEngine || !MHFaceFrame(Fs[0], Center, Fwd))
			{
				UE_LOG(LogBRMH, Warning, TEXT("BRMH PovCam: no active face / no view"));
				return;
			}
			const FRotator R = (Center - Eye).Rotation();
			const float Fov = FCString::Atof(*ArgValue(Args, TEXT("fov"), TEXT("8")));
			// step along the line of sight past the player's own first-person arms / weapon (same direction from the face)
			const float Fwd2 = FCString::Atof(*ArgValue(Args, TEXT("fwd"), TEXT("45")));
			const FVector CamP = Eye + (Center - Eye).GetSafeNormal() * FMath::Min(Fwd2, static_cast<float>(FVector::Dist(Eye, Center)) * 0.5f);
			GEngine->Exec(W, *FString::Printf(TEXT("br.human.Cam %.2f %.2f %.2f %.3f %.3f %.2f"), CamP.X, CamP.Y, CamP.Z, R.Pitch, R.Yaw, Fov));
			UE_LOG(LogBRMH, Display, TEXT("BRMH PovCam: player eye %s, camera %.0f cm along the line of sight -> face %.0f cm away"), *Eye.ToCompactString(),
			       FVector::Dist(Eye, CamP), FVector::Dist(Eye, Center));
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdLod(TEXT("br.mh.LOD"), TEXT("br.mh.LOD <n|-1>: force every MetaHuman face to LOD n (-1 = by distance)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			GLodOverride = Args.Num() > 0 ? FCString::Atoi(*Args[0]) : -1;
			UE_LOG(LogBRMH, Display, TEXT("BRMH LOD override %d"), GLodOverride);
		}));

	// W13 HAIR: what every MetaHuman groom renders from the player's view (and the scope's): screen size -> LOD -> geometry
	static FAutoConsoleCommandWithWorldAndArgs GCmdHairInfo(TEXT("br.mh.HairInfo"),
		TEXT("br.mh.HairInfo [target=...] [tag=x]: per MetaHuman groom: asset, LOD table (S/C/M, '-' = no geometry), visibility, forced LOD, the LOD the eye's view (and the scope's) selects and whether it has geometry. Lines 'BRMH HAIRINFO'; summary 'BRMH HAIRINFO <tag> summary: N grooms, B bald'"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const FString Tag = ArgValue(Args, TEXT("tag"), TEXT("-"));
			bool bCam = false;
			const FVector Eye = CameraLocation(W, &bCam);
			APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
			const float EyeFov = PC && PC->PlayerCameraManager ? PC->PlayerCameraManager->GetFOVAngle() : 90.f;
			const float EyeMul = HairScreenMultiple(EyeFov);
			FVector SEye, SFwd;
			float SFov = 0.f;
			const bool bScope = HairScopeView(W, SEye, SFwd, SFov);
			const float SMul = bScope ? 0.5f / FMath::Tan(FMath::DegreesToRadians(FMath::Max(0.1f, SFov) * 0.5f)) : 0.f;   // square capture (aspect 1)
			int32 N = 0, Bald = 0;
			for (UBRMHFaceComponent* Fc : Faces(W, Args, false))
			{
				TArray<UPrimitiveComponent*> Hc;
				Fc->GetHairComponents(Hc);
				for (UPrimitiveComponent* P : Hc)
				{
					UObject* A = GroomAssetOf(P);
					const TSharedPtr<const FHairLodTable> T = HairLodTable(A);
					if (!A || !T || !T->bRead)
					{
						continue;
					}
					const ILODSyncInterface* L = Cast<ILODSyncInterface>(P);
					const int32 Forced = L ? L->GetForceRenderedLOD() : -1;
					const double Dist = FMath::Max(1.0, FVector::Dist(P->Bounds.Origin, Eye));
					const float Size = FMath::Clamp(2.f * EyeMul * P->Bounds.SphereRadius / static_cast<float>(Dist), 0.f, 1.f);
					FString Per;
					bool bAnyGeo = false, bVisible = P->IsVisible() && !P->bHiddenInGame;
					for (int32 g = 0; g < T->Sizes.Num(); ++g)
					{
						int32 Li = Forced >= 0 ? FMath::Clamp(Forced, 0, T->Sizes[g].Num() - 1)
						                       : FMath::Clamp(FMath::FloorToInt(HairLodIndexAt(T->Sizes[g], Size)), 0, T->Sizes[g].Num() - 1);
						if (T->bAuto && T->Types[g][Li] == 0)
						{
							Li = T->Types[g].IndexOfByKey(0);   // auto LOD: the first strands LOD with a screen-size curve count (GroomManager ComputeHairLODIndex)
						}
						const bool bGeo = T->Vis[g][Li] && T->Has[g][Li];
						bAnyGeo |= bGeo;
						Per += FString::Printf(TEXT(" g%d:L%d%s%s"), g, Li, T->Types[g][Li] == 0 ? TEXT("S") : (T->Types[g][Li] == 1 ? TEXT("C") : TEXT("M")), bGeo ? TEXT("") : TEXT("-NONE"));
						if (bScope)
						{
							const double Sd = FMath::Max(1.0, FVector::Dist(P->Bounds.Origin, SEye));
							const float Ss = FMath::Clamp(2.f * SMul * P->Bounds.SphereRadius / static_cast<float>(Sd), 0.f, 1.f);
							const int32 Ls = FMath::Clamp(FMath::FloorToInt(HairLodIndexAt(T->Sizes[g], Ss)), 0, T->Sizes[g].Num() - 1);
							Per += FString::Printf(TEXT("/scope L%d"), Ls);
						}
					}
					const bool bHairSlot = A->GetName().StartsWith(TEXT("Hair_"));
					const bool bBald = bHairSlot && (!bVisible || !bAnyGeo);
					++N;
					Bald += bBald ? 1 : 0;
					UE_LOG(LogBRMH, Display, TEXT("BRMH HAIRINFO %s %s %s: [%s]%s vis %d forced %d dist %.1f m R %.0f cm size %.3f ->%s%s"), *Tag,
					       Fc->GetOwner() ? *Fc->GetOwner()->GetName() : TEXT("?"), *A->GetName(), *HairLodString(*T, 0), T->bAuto ? TEXT(" auto") : TEXT(""),
					       bVisible ? 1 : 0, Forced, Dist * 0.01, P->Bounds.SphereRadius, Size, *Per, bBald ? TEXT(" BALD") : TEXT(""));
				}
			}
			UE_LOG(LogBRMH, Display, TEXT("BRMH HAIRINFO %s summary: %d grooms, %d bald (hair grooms hidden or on a LOD without geometry); eye fov %.1f%s"), *Tag, N, Bald,
			       EyeFov, bScope ? *FString::Printf(TEXT(", scope fov %.2f"), SFov) : TEXT(""));
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdAnimTick(TEXT("br.mh.AnimTick"),
		TEXT("br.mh.AnimTick <always|rendered> [target=...]: face pose evaluation always (headless tests) or only when rendered (default)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			const bool bAlways = Args.Num() > 0 && Args[0] == TEXT("always");
			for (UBRMHFaceComponent* C : Faces(W, Args, false))
			{
				if (USkeletalMeshComponent* F = C->GetFaceMesh())
				{
					F->VisibilityBasedAnimTickOption = bAlways ? EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones
					                                           : EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
				}
			}
		}));

	static FAutoConsoleCommandWithWorldAndArgs GCmdStats(TEXT("br.mh.Stats"), TEXT("br.mh.Stats [reset]: game-thread cost of the MetaHuman face components"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
		{
			int64 U = 0;
			double S = 0.0;
			int32 A = 0;
			UBRMHFaceComponent::GetCostStats(U, S, A);
			UE_LOG(LogBRMH, Display, TEXT("BRMH STATS %d active, %lld updates, %.3f ms total, %.1f us per update"), A, U, S * 1e3, U > 0 ? S * 1e6 / U : 0.0);
			if (Args.Num() > 0 && Args[0] == TEXT("reset"))
			{
				UBRMHFaceComponent::ResetCostStats();
			}
		}));
}
