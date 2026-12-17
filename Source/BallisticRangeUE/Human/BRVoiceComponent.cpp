// BRVoiceComponent.cpp — W8 VOICE (2026-11-28). See BRVoiceComponent.h.
//
// Realism notes (numbers used in Config/BRData/Human/voice.json):
// - Vocal effort at 1 m (ANSI S3.5-1997 / Pearsons, Bennett & Fidell 1977, "Speech levels in various noise environments"):
//   normal ~60 dBA, raised ~66, loud ~72, shouted ~78-84 dBA; screams reach ~100 dB SPL (Arnal et al. 2015, Curr Biol,
//   "Human screams occupy a privileged niche in the communication soundscape"). Spherical spreading -6 dB per doubling of
//   distance, so a shout is still ~40 dBA (rural ambient) at ~100 m outdoors; quiet breathing (~35-45 dB at 1 m) is lost
//   in the ambient within a few metres. -> per-category attenuation profiles (scream / shout / speech / weak / breath).
// - Air absorption (ISO 9613-1, 20 C, 70 % RH): ~0.1 dB/100 m at 500 Hz, ~1 at 2 kHz, ~3 at 4 kHz, ~10 at 8 kHz ->
//   a gentle distance low-pass (top end dulls first).
// - Reaction latency to a sudden painful stimulus: startle / pain vocal onset ~100-250 ms (startle reflex latencies,
//   Landis & Hunt 1939; Yeomans & Frankland 2001); many gunshot victims first only gasp / grunt and feel the full pain a
//   second or more later (adrenaline; e.g. Dimsdale 1984 on injury without pain) -> immediate short reaction + delayed cry.
// - Agonal breathing: slow, irregular gasps (often < 10 per minute) after circulatory collapse (Clark et al. 1992,
//   "Incidence of agonal respirations in sudden cardiac arrest") -> unconscious-only "agonal" category, 5-14 s apart.
#include "Human/BRVoiceComponent.h"

#include "Components/AudioComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Human/BRHumanBrainComponent.h"
#include "Human/BRHumanTarget.h"
#include "Human/BRHumanTypes.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundConcurrency.h"
#include "TimerManager.h"
#include "UI/BRGameFlowSubsystem.h"
#include "UObject/StrongObjectPtr.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRVoice, Log, All);

namespace BRVoiceData
{
	struct FAttProfile
	{
		float InnerCm = 100.f, FalloffCm = 5000.f, DbAtMax = -55.f;
		float LpfMinCm = 1500.f, LpfMaxCm = 10000.f, LpfHzAtMax = 5000.f;
		bool bReverb = true;
	};

	struct FCatCfg
	{
		float Priority = 0.5f;
		float CooldownS = 2.f;
		float Volume = 1.f;
		FName Att = TEXT("speech");
		uint8 StateMask = 0x3;   // bit 0 alert, 1 impaired, 2 unconscious (3 dead never)
	};

	struct FStateCfg
	{
		FName Cat;
		float Prio = 0.5f;
		float RepMin = 0.f, RepMax = 0.f;
	};

	struct FCfg
	{
		bool bEnabled = true;
		bool bLog = true;
		float MasterVolume = 1.f, PitchJitter = 0.015f, VolumeJitter = 0.08f;
		int32 MaxVoices = 10;
		FString AttachBone = TEXT("head");
		TMap<FName, FCatCfg> Cats;
		TMap<FName, FAttProfile> Atts;
		TMap<FName, FName> VariantVoice;
		TMap<FName, float> VoicePitch;   // per-voice playback pitch (resampling: F0 + formants, i.e. vocal-tract size)
		// wound reactions
		bool bWound = true;
		float SevereJ = 450.f, ReactMinS = 0.08f, ReactMaxS = 0.22f, FollowAt = 0.35f, ScreamAt = 0.7f, FollowMinS = 0.7f, FollowMaxS = 1.8f;
		float StructuralAdd = 0.35f, ArterialAdd = 0.15f, OrganAdd = 0.2f, BoneAdd = 0.15f, LungAdd = 0.1f;
		float ImmediateSevereChance = 0.35f, FollowScreamChance = 0.55f;
		// breathing
		bool bBreathing = true;
		float BreathGapMin = 0.15f, BreathGapMax = 0.7f, ExertionHeavy = 0.45f, FearHeavy = 0.6f;
		int32 LaboredShock = 2;
		float CoughMinS = 7.f, CoughMaxS = 16.f, AgonalMinS = 5.f, AgonalMaxS = 14.f, AgonalMapMmHg = 50.f;
		// ambient while hurt
		bool bAmbient = true;
		float AmbientMinS = 4.f, AmbientMaxS = 9.f;
		// brain-state fallback lines
		bool bStateLines = true;
		TMap<uint8, FStateCfg> States;
		// content (FBRSettings::GoreLevel)
		TMap<int32, TSet<FName>> Mute;
		TMap<int32, TMap<FName, FName>> Subst;
	};

	struct FLine
	{
		FName Id, Voice, Cat;
		FString Asset, Text;
		float Dur = 0.f;
		bool bVerbal = true;
		TArray<FBRViseme> Vis;
		TArray<float> Env;
	};

	struct FDB
	{
		TArray<FLine> Lines;
		TMap<FName, TMap<FName, TArray<int32>>> ByVoice;
		TMap<FName, int32> ById;
	};

	static FCfg GCfg;
	static FDB GDB;
	static FDateTime GCfgStamp, GDbStamp;
	static double GLastCheck = -1.0;
	static bool GLoadedOnce = false;
	static TArray<TWeakObjectPtr<UBRVoiceComponent>> GLive;
	static int64 GSays = 0, GTicks = 0;
	static double GSayS = 0.0, GTickS = 0.0;
	static TMap<FName, TStrongObjectPtr<USoundAttenuation>> GAtt;
	static TStrongObjectPtr<USoundConcurrency> GConc;

	FString CfgPath() { return BRData::Root() / TEXT("Human") / TEXT("voice.json"); }
	FString DbPath() { return BRData::Root() / TEXT("Human") / TEXT("voice_lines.json"); }

	float NumF(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, float Def) { return static_cast<float>(BRData::Num(O, Key, Def)); }

	uint8 ParseStates(const TSharedPtr<FJsonObject>& O, uint8 Def)
	{
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!O.IsValid() || !O->TryGetArrayField(TEXT("states"), Arr))
		{
			return Def;
		}
		uint8 M = 0;
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			const FString S = V.IsValid() ? V->AsString() : FString();
			if (S == TEXT("alert")) { M |= 1; }
			else if (S == TEXT("impaired")) { M |= 2; }
			else if (S == TEXT("unconscious")) { M |= 4; }
		}
		return M;
	}

	bool StateFromName(const FString& S, uint8& Out)
	{
		static const TCHAR* Names[] = {TEXT("Calm"), TEXT("Alert"), TEXT("Afraid"), TEXT("Surrender"), TEXT("Pleading"), TEXT("Fleeing"),
		                               TEXT("Cowering"), TEXT("Hurt"), TEXT("Incapacitated"), TEXT("Unconscious"), TEXT("Dead")};
		for (uint8 I = 0; I < UE_ARRAY_COUNT(Names); ++I)
		{
			if (S.Equals(Names[I], ESearchCase::IgnoreCase))
			{
				Out = I;
				return true;
			}
		}
		return false;
	}

	const TCHAR* StateName(EBRHumanState S)
	{
		static const TCHAR* Names[] = {TEXT("Calm"), TEXT("Alert"), TEXT("Afraid"), TEXT("Surrender"), TEXT("Pleading"), TEXT("Fleeing"),
		                               TEXT("Cowering"), TEXT("Hurt"), TEXT("Incapacitated"), TEXT("Unconscious"), TEXT("Dead")};
		const uint8 I = static_cast<uint8>(S);
		return I < UE_ARRAY_COUNT(Names) ? Names[I] : TEXT("?");
	}

	void ParseCfg(const TSharedPtr<FJsonObject>& J)
	{
		FCfg C;
		if (J.IsValid())
		{
			C.bEnabled = BRData::Bool(J, TEXT("enabled"), C.bEnabled);
			C.bLog = BRData::Bool(J, TEXT("log"), C.bLog);
			C.MasterVolume = NumF(J, TEXT("masterVolume"), C.MasterVolume);
			C.PitchJitter = NumF(J, TEXT("pitchJitter"), C.PitchJitter);
			C.VolumeJitter = NumF(J, TEXT("volumeJitter"), C.VolumeJitter);
			C.MaxVoices = FMath::Max(1, static_cast<int32>(BRData::Num(J, TEXT("maxVoices"), C.MaxVoices)));
			C.AttachBone = BRData::Str(J, TEXT("attachBone"), C.AttachBone);
			if (const TSharedPtr<FJsonObject> A = BRData::Obj(J, TEXT("attenuation")))
			{
				for (const auto& KV : A->Values)
				{
					const TSharedPtr<FJsonObject> P = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
					if (!P.IsValid()) { continue; }
					FAttProfile Pr;
					Pr.InnerCm = NumF(P, TEXT("innerCm"), Pr.InnerCm);
					Pr.FalloffCm = NumF(P, TEXT("falloffCm"), Pr.FalloffCm);
					Pr.DbAtMax = NumF(P, TEXT("dbAtMax"), Pr.DbAtMax);
					Pr.LpfMinCm = NumF(P, TEXT("lpfMinCm"), Pr.LpfMinCm);
					Pr.LpfMaxCm = NumF(P, TEXT("lpfMaxCm"), Pr.LpfMaxCm);
					Pr.LpfHzAtMax = NumF(P, TEXT("lpfHzAtMax"), Pr.LpfHzAtMax);
					Pr.bReverb = BRData::Bool(P, TEXT("reverb"), Pr.bReverb);
					C.Atts.Add(FName(*FString(*KV.Key)), Pr);
				}
			}
			if (const TSharedPtr<FJsonObject> Cs = BRData::Obj(J, TEXT("categories")))
			{
				for (const auto& KV : Cs->Values)
				{
					const TSharedPtr<FJsonObject> P = KV.Value.IsValid() ? KV.Value->AsObject() : nullptr;
					if (!P.IsValid()) { continue; }
					FCatCfg Cc;
					Cc.Priority = NumF(P, TEXT("priority"), Cc.Priority);
					Cc.CooldownS = NumF(P, TEXT("cooldownS"), Cc.CooldownS);
					Cc.Volume = NumF(P, TEXT("volume"), Cc.Volume);
					Cc.Att = FName(*BRData::Str(P, TEXT("attenuation"), Cc.Att.ToString()));
					Cc.StateMask = ParseStates(P, Cc.StateMask);
					C.Cats.Add(FName(*FString(*KV.Key)), Cc);
				}
			}
			if (const TSharedPtr<FJsonObject> Vv = BRData::Obj(J, TEXT("variantVoice")))
			{
				for (const auto& KV : Vv->Values)
				{
					if (KV.Value.IsValid()) { C.VariantVoice.Add(FName(*FString(*KV.Key)), FName(*KV.Value->AsString())); }
				}
			}
			if (const TSharedPtr<FJsonObject> Vo = BRData::Obj(J, TEXT("voices")))
			{
				for (const auto& KV : Vo->Values)
				{
					const TSharedPtr<FJsonObject> P = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
					if (P.IsValid()) { C.VoicePitch.Add(FName(*FString(*KV.Key)), FMath::Clamp(NumF(P, TEXT("pitch"), 1.f), 0.5f, 2.f)); }
				}
			}
			if (const TSharedPtr<FJsonObject> W = BRData::Obj(J, TEXT("wound")))
			{
				C.bWound = BRData::Bool(W, TEXT("enabled"), C.bWound);
				C.SevereJ = NumF(W, TEXT("severeJ"), C.SevereJ);
				C.ReactMinS = NumF(W, TEXT("reactMinS"), C.ReactMinS);
				C.ReactMaxS = NumF(W, TEXT("reactMaxS"), C.ReactMaxS);
				C.FollowAt = NumF(W, TEXT("followAt"), C.FollowAt);
				C.ScreamAt = NumF(W, TEXT("screamAt"), C.ScreamAt);
				C.FollowMinS = NumF(W, TEXT("followMinS"), C.FollowMinS);
				C.FollowMaxS = NumF(W, TEXT("followMaxS"), C.FollowMaxS);
				C.StructuralAdd = NumF(W, TEXT("structuralAdd"), C.StructuralAdd);
				C.ArterialAdd = NumF(W, TEXT("arterialAdd"), C.ArterialAdd);
				C.OrganAdd = NumF(W, TEXT("organAdd"), C.OrganAdd);
				C.BoneAdd = NumF(W, TEXT("boneAdd"), C.BoneAdd);
				C.LungAdd = NumF(W, TEXT("lungAdd"), C.LungAdd);
				C.ImmediateSevereChance = NumF(W, TEXT("immediateSevereChance"), C.ImmediateSevereChance);
				C.FollowScreamChance = NumF(W, TEXT("followScreamChance"), C.FollowScreamChance);
			}
			if (const TSharedPtr<FJsonObject> B = BRData::Obj(J, TEXT("breathing")))
			{
				C.bBreathing = BRData::Bool(B, TEXT("enabled"), C.bBreathing);
				C.BreathGapMin = NumF(B, TEXT("gapMinS"), C.BreathGapMin);
				C.BreathGapMax = NumF(B, TEXT("gapMaxS"), C.BreathGapMax);
				C.ExertionHeavy = NumF(B, TEXT("exertionHeavy"), C.ExertionHeavy);
				C.FearHeavy = NumF(B, TEXT("fearHeavy"), C.FearHeavy);
				C.LaboredShock = static_cast<int32>(BRData::Num(B, TEXT("laboredShockClass"), C.LaboredShock));
				C.CoughMinS = NumF(B, TEXT("coughMinS"), C.CoughMinS);
				C.CoughMaxS = NumF(B, TEXT("coughMaxS"), C.CoughMaxS);
				C.AgonalMinS = NumF(B, TEXT("agonalMinS"), C.AgonalMinS);
				C.AgonalMaxS = NumF(B, TEXT("agonalMaxS"), C.AgonalMaxS);
				C.AgonalMapMmHg = NumF(B, TEXT("agonalMapMmHg"), C.AgonalMapMmHg);
			}
			if (const TSharedPtr<FJsonObject> Am = BRData::Obj(J, TEXT("ambient")))
			{
				C.bAmbient = BRData::Bool(Am, TEXT("enabled"), C.bAmbient);
				C.AmbientMinS = NumF(Am, TEXT("minS"), C.AmbientMinS);
				C.AmbientMaxS = NumF(Am, TEXT("maxS"), C.AmbientMaxS);
			}
			if (const TSharedPtr<FJsonObject> St = BRData::Obj(J, TEXT("stateLines")))
			{
				C.bStateLines = BRData::Bool(St, TEXT("enabled"), C.bStateLines);
				for (const auto& KV : St->Values)
				{
					uint8 S = 0;
					const TSharedPtr<FJsonObject> P = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
					if (!P.IsValid() || !StateFromName(FString(*KV.Key), S)) { continue; }
					FStateCfg Sc;
					Sc.Cat = FName(*BRData::Str(P, TEXT("category")));
					Sc.Prio = NumF(P, TEXT("priority"), Sc.Prio);
					Sc.RepMin = NumF(P, TEXT("repeatMinS"), 0.f);
					Sc.RepMax = NumF(P, TEXT("repeatMaxS"), 0.f);
					C.States.Add(S, Sc);
				}
			}
			if (const TSharedPtr<FJsonObject> Ct = BRData::Obj(J, TEXT("content")))
			{
				for (const auto& KV : Ct->Values)
				{
					// "goreLevel0": {"mute": [...], "substitute": {"scream": "pain_light"}}
					const FString K(*KV.Key);
					if (!K.StartsWith(TEXT("goreLevel"))) { continue; }
					const int32 Lvl = FCString::Atoi(*K.Mid(9));
					const TSharedPtr<FJsonObject> P = KV.Value.IsValid() && KV.Value->Type == EJson::Object ? KV.Value->AsObject() : nullptr;
					if (!P.IsValid()) { continue; }
					const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
					if (P->TryGetArrayField(TEXT("mute"), Arr))
					{
						TSet<FName>& M = C.Mute.FindOrAdd(Lvl);
						for (const TSharedPtr<FJsonValue>& V : *Arr) { if (V.IsValid()) { M.Add(FName(*V->AsString())); } }
					}
					if (const TSharedPtr<FJsonObject> Sb = BRData::Obj(P, TEXT("substitute")))
					{
						TMap<FName, FName>& M = C.Subst.FindOrAdd(Lvl);
						for (const auto& SV : Sb->Values) { if (SV.Value.IsValid()) { M.Add(FName(*FString(*SV.Key)), FName(*SV.Value->AsString())); } }
					}
				}
			}
		}
		GCfg = MoveTemp(C);
		GAtt.Reset();   // rebuilt from the new profiles on next use
		if (GConc.IsValid())
		{
			GConc->Concurrency.MaxCount = GCfg.MaxVoices;
		}
	}

	void ParseDb(const TSharedPtr<FJsonObject>& J)
	{
		FDB D;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (J.IsValid() && J->TryGetArrayField(TEXT("lines"), Arr))
		{
			D.Lines.Reserve(Arr->Num());
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
				if (!O.IsValid()) { continue; }
				FLine L;
				L.Id = FName(*BRData::Str(O, TEXT("id")));
				L.Voice = FName(*BRData::Str(O, TEXT("voice")));
				L.Cat = FName(*BRData::Str(O, TEXT("cat")));
				L.Asset = BRData::Str(O, TEXT("asset"));
				L.Text = BRData::Str(O, TEXT("text"));
				L.Dur = NumF(O, TEXT("dur"), 1.f);
				L.bVerbal = BRData::Num(O, TEXT("verbal"), 1.0) != 0.0;
				const TArray<TSharedPtr<FJsonValue>>* Vis = nullptr;
				if (O->TryGetArrayField(TEXT("vis"), Vis))   // flat [t, viseme, weight, ...]
				{
					for (int32 I = 0; I + 2 < Vis->Num(); I += 3)
					{
						FBRViseme K;
						K.TimeS = static_cast<float>((*Vis)[I]->AsNumber());
						K.Viseme = static_cast<uint8>(FMath::Clamp(static_cast<int32>((*Vis)[I + 1]->AsNumber()), 0, 14));
						K.Weight = static_cast<float>((*Vis)[I + 2]->AsNumber());
						L.Vis.Add(K);
					}
				}
				const TArray<TSharedPtr<FJsonValue>>* Env = nullptr;
				if (O->TryGetArrayField(TEXT("env"), Env))   // 30 Hz, 0..100
				{
					L.Env.Reserve(Env->Num());
					for (const TSharedPtr<FJsonValue>& E : *Env) { L.Env.Add(static_cast<float>(E->AsNumber()) * 0.01f); }
				}
				if (L.Id.IsNone() || L.Asset.IsEmpty()) { continue; }
				const int32 Idx = D.Lines.Add(MoveTemp(L));
				const FLine& Ln = D.Lines[Idx];
				D.ById.Add(Ln.Id, Idx);
				D.ByVoice.FindOrAdd(Ln.Voice).FindOrAdd(Ln.Cat).Add(Idx);
			}
		}
		GDB = MoveTemp(D);
	}

	/** Loads / hot-reloads voice.json and voice_lines.json (timestamp check at most every 2 s). */
	void Ensure(bool bForce = false)
	{
		const double Now = FPlatformTime::Seconds();
		if (!bForce && GLoadedOnce && Now - GLastCheck < 2.0)
		{
			return;
		}
		GLastCheck = Now;
		const FDateTime Cs = IFileManager::Get().GetTimeStamp(*CfgPath());
		if (bForce || !GLoadedOnce || Cs != GCfgStamp)
		{
			GCfgStamp = Cs;
			ParseCfg(BRData::LoadJsonFile(CfgPath()));
			UE_LOG(LogBRVoice, Log, TEXT("BRVOICE config loaded: %d categories, %d attenuation profiles, max %d voices"), GCfg.Cats.Num(), GCfg.Atts.Num(), GCfg.MaxVoices);
		}
		const FDateTime Ds = IFileManager::Get().GetTimeStamp(*DbPath());
		if (bForce || !GLoadedOnce || Ds != GDbStamp)
		{
			GDbStamp = Ds;
			const double T0 = FPlatformTime::Seconds();
			ParseDb(BRData::LoadJsonFile(DbPath()));
			UE_LOG(LogBRVoice, Log, TEXT("BRVOICE lines loaded: %d lines, %d voices (%.1f ms)"), GDB.Lines.Num(), GDB.ByVoice.Num(), (FPlatformTime::Seconds() - T0) * 1000.0);
		}
		GLoadedOnce = true;
	}

	const FCatCfg& Cat(FName C)
	{
		static const FCatCfg Def;
		const FCatCfg* F = GCfg.Cats.Find(C);
		return F ? *F : Def;
	}

	USoundAttenuation* Att(FName Name, const FAttProfile** OutProfile = nullptr)
	{
		static const FAttProfile DefP;
		const FAttProfile* P = GCfg.Atts.Find(Name);
		if (!P) { P = &DefP; }
		if (OutProfile) { *OutProfile = P; }
		if (TStrongObjectPtr<USoundAttenuation>* F = GAtt.Find(Name))
		{
			return F->Get();
		}
		USoundAttenuation* A = NewObject<USoundAttenuation>(GetTransientPackage());
		FSoundAttenuationSettings& S = A->Attenuation;
		S.bAttenuate = true;
		S.bSpatialize = true;
		S.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		S.AttenuationShape = EAttenuationShape::Sphere;
		S.AttenuationShapeExtents = FVector(P->InnerCm, 0.0f, 0.0f);
		S.FalloffDistance = FMath::Max(10.f, P->FalloffCm - P->InnerCm);
		S.dBAttenuationAtMax = P->DbAtMax;
		S.bAttenuateWithLPF = true;
		S.LPFRadiusMin = P->LpfMinCm;
		S.LPFRadiusMax = P->LpfMaxCm;
		S.LPFFrequencyAtMin = 20000.0f;
		S.LPFFrequencyAtMax = P->LpfHzAtMax;
		S.bEnableReverbSend = P->bReverb;
		GAtt.Add(Name, TStrongObjectPtr<USoundAttenuation>(A));
		return A;
	}

	USoundConcurrency* Conc()
	{
		if (!GConc.IsValid())
		{
			USoundConcurrency* C = NewObject<USoundConcurrency>(GetTransientPackage(), TEXT("BRVoiceConcurrency"));
			C->Concurrency.MaxCount = GCfg.MaxVoices;
			C->Concurrency.ResolutionRule = EMaxConcurrentResolutionRule::StopLowestPriorityThenPreventNew;
			GConc.Reset(C);
		}
		return GConc.Get();
	}

	int32 GoreLevel(const UObject* Ctx)
	{
		if (const UBRSettingsSubsystem* S = UBRSettingsSubsystem::Get(Ctx))
		{
			return S->GetSettings().GoreLevel;
		}
		return 2;
	}

	double Rand(double A, double B) { return FMath::FRandRange(A, B); }
}


// ─────────────────────────────────────────────────────────────────────────────────────────────────────────────────────
UBRVoiceComponent::UBRVoiceComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickInterval = 0.05f;   // 20 Hz: reaction delays are 80-250 ms
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

ABRHumanTarget* UBRVoiceComponent::Target() const
{
	return Cast<ABRHumanTarget>(GetOwner());
}

void UBRVoiceComponent::BeginPlay()
{
	Super::BeginPlay();
	BRVoiceData::Ensure();
	BRVoiceData::GLive.RemoveAll([](const TWeakObjectPtr<UBRVoiceComponent>& P) { return !P.IsValid(); });
	BRVoiceData::GLive.Add(this);
	ABRHumanTarget* H = Target();
	// voice of this variant: voice.json variantVoice, else the variant id without the LOOK 'h' suffix, else by sex
	const FName Var = H ? H->GetVariant() : NAME_None;
	if (const FName* F = BRVoiceData::GCfg.VariantVoice.Find(Var))
	{
		VoiceId = *F;
	}
	else
	{
		FString S = Var.ToString();
		if (S.EndsWith(TEXT("h")) && !BRVoiceData::GDB.ByVoice.Contains(Var)) { S.LeftChopInline(1); }
		VoiceId = FName(*S);
		if (!BRVoiceData::GDB.ByVoice.Contains(VoiceId))
		{
			VoiceId = (H && H->IsFemale()) ? FName(TEXT("f01")) : FName(TEXT("m01"));
		}
	}
	if (H)
	{
		WoundHandle = H->OnWound.AddUObject(this, &UBRVoiceComponent::HandleWound);
		IncapHandle = H->OnIncap.AddUObject(this, &UBRVoiceComponent::HandleIncap);
		DeathHandle = H->OnDeath.AddUObject(this, &UBRVoiceComponent::HandleDeath);
	}
	if (AActor* Ow = GetOwner())
	{
		if (UBRHumanBrainComponent* B = Ow->FindComponentByClass<UBRHumanBrainComponent>())
		{
			Brain = B;
			BrainState = B->GetState();
			StateHandle = B->OnStateChanged.AddUObject(this, &UBRVoiceComponent::HandleStateChanged);
		}
	}
	const TMap<FName, TArray<int32>>* Cats = BRVoiceData::GDB.ByVoice.Find(VoiceId);
	int32 N = 0;
	TArray<FSoftObjectPath> Paths;
	if (Cats)
	{
		for (const auto& KV : *Cats)
		{
			N += KV.Value.Num();
			for (int32 I : KV.Value) { Paths.Add(FSoftObjectPath(BRVoiceData::GDB.Lines[I].Asset)); }
		}
	}
	// the first Say of a line used to sync-load its SoundWave (~1-20 ms hitch at the moment of a hit): stream them in now
	if (Paths.Num() > 0 && UAssetManager::IsInitialized())
	{
		Preload = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths, FStreamableDelegate(), FStreamableManager::AsyncLoadHighPriority);
	}
	UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s: variant %s -> voice %s (%d lines in %d categories), brain %s"), H ? *H->GetName() : TEXT("?"),
	       *Var.ToString(), *VoiceId.ToString(), N, Cats ? Cats->Num() : 0, Brain.IsValid() ? TEXT("yes") : TEXT("no"));
}

void UBRVoiceComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	if (ABRHumanTarget* H = Target())
	{
		H->OnWound.Remove(WoundHandle);
		H->OnIncap.Remove(IncapHandle);
		H->OnDeath.Remove(DeathHandle);
	}
	if (UBRHumanBrainComponent* B = Brain.Get())
	{
		B->OnStateChanged.Remove(StateHandle);
	}
	if (UAudioComponent* A = Audio.Get())
	{
		A->Stop();
	}
	if (Preload.IsValid())
	{
		Preload->ReleaseHandle();
		Preload.Reset();
	}
	BRVoiceData::GLive.Remove(this);
	Super::EndPlay(Reason);
}

int32 UBRVoiceComponent::ConsciousnessLevel() const
{
	int32 L = 0;
	if (const ABRHumanTarget* H = Target())
	{
		L = static_cast<int32>(H->Vitals.State);   // Alert 0, Impaired 1, Unconscious 2, Dead 3
	}
	if (BrainState == EBRHumanState::Dead) { L = 3; }
	else if (BrainState == EBRHumanState::Unconscious) { L = FMath::Max(L, 2); }
	if (bDead) { L = 3; }
	return L;
}

FName UBRVoiceComponent::ResolveCategory(FName Category) const
{
	const int32 G = BRVoiceData::GoreLevel(this);
	if (const TMap<FName, FName>* S = BRVoiceData::GCfg.Subst.Find(G))
	{
		if (const FName* F = S->Find(Category)) { return *F; }
	}
	return Category;
}

bool UBRVoiceComponent::PassesGates(FName Category, float Priority, FString* OutWhy) const
{
	auto Why = [OutWhy](const TCHAR* W) { if (OutWhy) { *OutWhy = W; } return false; };
	if (!BRVoiceData::GCfg.bEnabled) { return Why(TEXT("disabled")); }
	if (const TSet<FName>* M = BRVoiceData::GCfg.Mute.Find(BRVoiceData::GoreLevel(this)))
	{
		if (M->Contains(Category)) { return Why(TEXT("content setting (gore level)")); }
	}
	const TMap<FName, TArray<int32>>* Cats = BRVoiceData::GDB.ByVoice.Find(VoiceId);
	if (!Cats || !Cats->Contains(Category)) { return Why(TEXT("no lines")); }
	const int32 L = ConsciousnessLevel();
	if (L >= 3) { return Why(TEXT("dead")); }
	if (bSilenced) { return Why(TEXT("silenced (CNS)")); }
	const BRVoiceData::FCatCfg& Cc = BRVoiceData::Cat(Category);
	if (!(Cc.StateMask & (1 << L))) { return Why(L >= 2 ? TEXT("unconscious") : TEXT("state gate")); }
	const UWorld* W = GetWorld();
	const double Now = W ? W->GetTimeSeconds() : 0.0;
	if (const double* Last = LastSaid.Find(Category))
	{
		if (Now - *Last < Cc.CooldownS) { return Why(TEXT("cool-down")); }
	}
	if (bSpeaking && Priority <= CurrentPriority) { return Why(TEXT("busy (lower or equal priority)")); }
	return true;
}

int32 UBRVoiceComponent::PickLine(FName Category)
{
	const TMap<FName, TArray<int32>>* Cats = BRVoiceData::GDB.ByVoice.Find(VoiceId);
	const TArray<int32>* Pool = Cats ? Cats->Find(Category) : nullptr;
	if (!Pool || Pool->Num() == 0) { return INDEX_NONE; }
	TArray<int32>& Recent = RecentPicks.FindOrAdd(Category);
	// no immediate repeat: avoid the last min(2, n-1) picks
	const int32 Avoid = FMath::Min(2, Pool->Num() - 1);
	while (Recent.Num() > Avoid) { Recent.RemoveAt(0); }
	TArray<int32, TInlineAllocator<32>> Choices;
	for (int32 I : *Pool) { if (!Recent.Contains(I)) { Choices.Add(I); } }
	if (Choices.Num() == 0) { Choices.Append(*Pool); }
	const int32 Pick = Choices[FMath::RandRange(0, Choices.Num() - 1)];
	Recent.Add(Pick);
	return Pick;
}

bool UBRVoiceComponent::Say(FName Category, float Priority)
{
	const double T0 = FPlatformTime::Seconds();
	BRVoiceData::Ensure();
	const FName Cat = ResolveCategory(Category);
	FString Why;
	bool bOk = PassesGates(Cat, Priority, &Why);
	if (bOk)
	{
		const int32 Idx = PickLine(Cat);
		bOk = Idx != INDEX_NONE && StartLine(Idx, Priority, false);
	}
	else if (BRVoiceData::GCfg.bLog)
	{
		UE_LOG(LogBRVoice, Verbose, TEXT("BRVOICE %s skip %s (%s)"), *GetNameSafe(GetOwner()), *Cat.ToString(), *Why);
	}
	++BRVoiceData::GSays;
	BRVoiceData::GSayS += FPlatformTime::Seconds() - T0;
	return bOk;
}

bool UBRVoiceComponent::SayLine(FName LineId, float Priority)
{
	BRVoiceData::Ensure();
	const int32* Idx = BRVoiceData::GDB.ById.Find(LineId);
	if (!Idx) { return false; }
	FString Why;
	if (!PassesGates(BRVoiceData::GDB.Lines[*Idx].Cat, Priority, &Why))
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s skip line %s (%s)"), *GetNameSafe(GetOwner()), *LineId.ToString(), *Why);
		return false;
	}
	return StartLine(*Idx, Priority, false);
}

bool UBRVoiceComponent::StartLine(int32 LineIndex, float Priority, bool bForce)
{
	if (!BRVoiceData::GDB.Lines.IsValidIndex(LineIndex)) { return false; }
	const BRVoiceData::FLine& L = BRVoiceData::GDB.Lines[LineIndex];
	UWorld* W = GetWorld();
	ABRHumanTarget* H = Target();
	if (!W || !H) { return false; }
	const double Now = W->GetTimeSeconds();
	// sound (cached per component; a USoundWave is ~50-300 KB)
	USoundBase* S = nullptr;
	if (TObjectPtr<USoundBase>* F = SoundCache.Find(L.Id))
	{
		S = F->Get();
	}
	else
	{
		S = LoadObject<USoundBase>(nullptr, *L.Asset, nullptr, LOAD_NoWarn | LOAD_Quiet);
		SoundCache.Add(L.Id, S);
	}
	if (UAudioComponent* Old = Audio.Get())
	{
		if (Old->IsPlaying()) { Old->FadeOut(0.06f, 0.f); }
	}
	Audio.Reset();
	const BRVoiceData::FCatCfg& Cc = BRVoiceData::Cat(L.Cat);
	const BRVoiceData::FAttProfile* Prof = nullptr;
	USoundAttenuation* A = BRVoiceData::Att(Cc.Att, &Prof);
	const float Vol = BRVoiceData::GCfg.MasterVolume * Cc.Volume * (1.f - FMath::FRand() * BRVoiceData::GCfg.VolumeJitter);
	const float* VoiceP = BRVoiceData::GCfg.VoicePitch.Find(VoiceId);
	const float Pitch = (VoiceP ? *VoiceP : 1.f) * (1.f + FMath::FRandRange(-BRVoiceData::GCfg.PitchJitter, BRVoiceData::GCfg.PitchJitter));
	USkeletalMeshComponent* BodyMesh = H->GetBody();
	const FName Bone(*BRVoiceData::GCfg.AttachBone);
	const FName AttachTo = BodyMesh && BodyMesh->GetBoneIndex(Bone) != INDEX_NONE ? Bone : NAME_None;
	UAudioComponent* AC = nullptr;
	if (S && BodyMesh && W->IsGameWorld())
	{
		AC = UGameplayStatics::SpawnSoundAttached(S, BodyMesh, AttachTo, FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset,
		                                          true, Vol, Pitch, 0.f, A, BRVoiceData::Conc(), true);
		if (AC)
		{
			AC->bOverridePriority = true;
			AC->Priority = 1.f + 3.f * FMath::Clamp(Priority, 0.f, 1.f);   // speech / pain outrank breathing at the voice limit
		}
	}
	Audio = AC;
	Current = FBRVoiceLineInfo();
	Current.Category = L.Cat;
	Current.LineId = L.Id;
	Current.Text = L.Text;
	Current.DurationS = L.Dur / Pitch;
	Current.Visemes = L.Vis;
	Current.Loudness = L.Env;
	Current.bVerbal = L.bVerbal;
	if (!FMath::IsNearlyEqual(Pitch, 1.f))
	{
		for (FBRViseme& V : Current.Visemes) { V.TimeS /= Pitch; }
	}
	bSpeaking = true;
	CurrentPriority = Priority;
	StartedAt = Now;
	EndsAt = Now + Current.DurationS;
	LastSaid.Add(L.Cat, Now);
	if (BRVoiceData::GCfg.bLog)
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s voice=%s say %s line=%s prio=%.2f dur=%.2f att=%s(inner %.0f falloff %.0f m, %.0f dB, lpf %.0f Hz) vol=%.2f pitch=%.3f audio=%d vis=%d env=%d%s '%s'"),
		       *H->GetName(), *VoiceId.ToString(), *L.Cat.ToString(), *L.Id.ToString(), Priority, Current.DurationS, *Cc.Att.ToString(),
		       Prof ? Prof->InnerCm : 0.f, Prof ? Prof->FalloffCm / 100.f : 0.f, Prof ? Prof->DbAtMax : 0.f, Prof ? Prof->LpfHzAtMax : 0.f, Vol, Pitch,
		       AC ? 1 : 0, Current.Visemes.Num(), Current.Loudness.Num(), S ? TEXT("") : TEXT(" SOUND MISSING"), *L.Text);
	}
	OnVoiceLine.Broadcast(Current);
	return true;
}

// W13 VOICE (2026-12-05): campaign dialogue lines through this person's voice (FACE / MH face lip sync). See the header.
bool UBRVoiceComponent::PlayExternalLine(USoundBase* Sound, const FBRVoiceLineInfo& Info, float Priority, float VolumeScale, FName Attenuation)
{
	BRVoiceData::Ensure();
	UWorld* W = GetWorld();
	ABRHumanTarget* H = Target();
	if (!W || !H) { return false; }
	const int32 Lvl = ConsciousnessLevel();
	const TCHAR* Why = Lvl >= 3 ? TEXT("dead") : bSilenced ? TEXT("silenced (CNS)") : Lvl >= 2 ? TEXT("unconscious")
	                 : (bSpeaking && CurrentPriority >= Priority) ? TEXT("busy (higher or equal priority)") : nullptr;
	if (Why)
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s skip external line %s (%s)"), *H->GetName(), *Info.LineId.ToString(), Why);
		return false;
	}
	const double Now = W->GetTimeSeconds();
	if (UAudioComponent* Old = Audio.Get())
	{
		if (Old->IsPlaying()) { Old->FadeOut(0.06f, 0.f); }
	}
	Audio.Reset();
	UAudioComponent* AC = nullptr;
	const FName AttName = Attenuation.IsNone() ? FName(TEXT("speech")) : Attenuation;
	USkeletalMeshComponent* BodyMesh = H->GetBody();
	if (Sound && BodyMesh && W->IsGameWorld())
	{
		const BRVoiceData::FAttProfile* Prof = nullptr;
		USoundAttenuation* A = BRVoiceData::Att(AttName, &Prof);
		const FName Bone(*BRVoiceData::GCfg.AttachBone);
		const FName AttachTo = BodyMesh->GetBoneIndex(Bone) != INDEX_NONE ? Bone : NAME_None;
		AC = UGameplayStatics::SpawnSoundAttached(Sound, BodyMesh, AttachTo, FVector::ZeroVector, FRotator::ZeroRotator, EAttachLocation::KeepRelativeOffset, true,
		                                          BRVoiceData::GCfg.MasterVolume * VolumeScale, 1.f, 0.f, A, BRVoiceData::Conc(), true);
		if (AC)
		{
			AC->bOverridePriority = true;
			AC->Priority = 1.f + 3.f * FMath::Clamp(Priority, 0.f, 1.f);
		}
	}
	Audio = AC;
	Current = Info;
	if (Current.Category.IsNone()) { Current.Category = TEXT("campaign"); }
	Current.DurationS = FMath::Max(0.05f, Info.DurationS);
	bSpeaking = true;
	CurrentPriority = Priority;
	StartedAt = Now;
	EndsAt = Now + Current.DurationS;
	if (BRVoiceData::GCfg.bLog)
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s voice=%s external line=%s prio=%.2f dur=%.2f att=%s audio=%d vis=%d env=%d '%s'"), *H->GetName(), *VoiceId.ToString(),
		       *Info.LineId.ToString(), Priority, Current.DurationS, *AttName.ToString(), AC ? 1 : 0, Current.Visemes.Num(), Current.Loudness.Num(), *Info.Text.Left(60));
	}
	OnVoiceLine.Broadcast(Current);
	return true;
}

void UBRVoiceComponent::StopSpeaking()
{
	if (UAudioComponent* A = Audio.Get())
	{
		if (A->IsPlaying()) { A->FadeOut(0.12f, 0.f); }
	}
	Audio.Reset();
	if (bSpeaking)
	{
		if (const UWorld* W = GetWorld()) { LastLineEnd = W->GetTimeSeconds(); }
	}
	bSpeaking = false;
	CurrentPriority = 0.f;
	EndsAt = -1.0;
}

float UBRVoiceComponent::GetPlaybackTime() const
{
	const UWorld* W = GetWorld();
	return bSpeaking && W ? static_cast<float>(W->GetTimeSeconds() - StartedAt) : -1.f;
}

void UBRVoiceComponent::Schedule(FName Category, float Priority, float DelayS, bool bReaction)
{
	const UWorld* W = GetWorld();
	if (!W) { return; }
	FPendingSay P;
	P.At = W->GetTimeSeconds() + DelayS;
	P.Category = Category;
	P.Priority = Priority;
	P.bReaction = bReaction;
	Pending.Add(P);
	// rapid fire: keep the 3 strongest pending reactions
	if (Pending.Num() > 3)
	{
		Pending.Sort([](const FPendingSay& A, const FPendingSay& B) { return A.Priority > B.Priority; });
		Pending.SetNum(3);
	}
}

// ─── events ──────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRVoiceComponent::HandleWound(const FBRWoundEvent& Wd)
{
	BRVoiceData::Ensure();
	const UWorld* W = GetWorld();
	if (!W || bDead || bSilenced) { return; }
	++WoundCount;
	LastWoundAt = W->GetTimeSeconds();
	if (Wd.bCNS)
	{
		// WOUND's bCNS = brain, brain stem or cord C1-C4 (BRWoundComponent: FBI 1989 / report CNS tiers): unconscious, or
		// apnoeic (C3-C5 phrenic: no air to phonate) -> silence. Lower cord hits (paraplegia, OnIncap "cns" without bCNS)
		// leave the person conscious and screaming: those go through the normal reaction below.
		bSilenced = true;
		Pending.Reset();
		StopSpeaking();
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s wound #%d CNS (%s) -> silent"), *GetNameSafe(GetOwner()), Wd.Id,
		       Wd.CordLevel.IsNone() ? TEXT("brain / stem") : *Wd.CordLevel.ToString());
		return;
	}
	bool bArterial = false, bOrgan = false, bLung = false;
	for (const FBRWoundSegment& S : Wd.Channel)
	{
		switch (S.Tissue)
		{
		case EBRTissue::Lung: bLung = true; break;
		case EBRTissue::Liver: case EBRTissue::Spleen: case EBRTissue::Kidney: case EBRTissue::Bowel: case EBRTissue::Stomach: bOrgan = true; break;
		default: break;
		}
	}
	for (const FBRBleed& B : Wd.Bleeds)
	{
		bArterial |= B.Kind == EBRBleedKind::Arterial;
		bLung |= B.Target == EBRBleedTarget::Thorax;
	}
	bLungWound |= bLung;
	bAbdomenWound |= bOrgan;
	const float Sev = FMath::Clamp(FMath::Clamp(Wd.DepositedJ / FMath::Max(1.f, BRVoiceData::GCfg.SevereJ), 0.f, 1.f) * 0.6f + (Wd.bStructural ? BRVoiceData::GCfg.StructuralAdd : 0.f) +
	                               (bArterial ? BRVoiceData::GCfg.ArterialAdd : 0.f) + (bOrgan ? BRVoiceData::GCfg.OrganAdd : 0.f) + (Wd.bBoneStrike ? BRVoiceData::GCfg.BoneAdd : 0.f) +
	                               (bLung ? BRVoiceData::GCfg.LungAdd : 0.f), 0.f, 1.f);
	WorstSeverity = FMath::Max(WorstSeverity, Sev);
	if (!BRVoiceData::GCfg.bWound) { return; }
	// immediate: a sharp grunt / gasp (or a cry for a crushing hit), 80-220 ms after the hit
	const bool bImmSevere = Sev >= BRVoiceData::GCfg.ScreamAt && FMath::FRand() < BRVoiceData::GCfg.ImmediateSevereChance;
	const FName Imm = bImmSevere ? FName(TEXT("pain_severe")) : FName(TEXT("pain_light"));
	Schedule(Imm, BRVoiceData::Cat(Imm).Priority, static_cast<float>(BRVoiceData::Rand(BRVoiceData::GCfg.ReactMinS, BRVoiceData::GCfg.ReactMaxS)), true);
	FName Follow = NAME_None;
	if (Sev >= BRVoiceData::GCfg.FollowAt)
	{
		// the pain arrives a moment later: cries, a scream for the worst injuries
		Follow = Sev >= BRVoiceData::GCfg.ScreamAt && FMath::FRand() < BRVoiceData::GCfg.FollowScreamChance ? FName(TEXT("scream")) : FName(TEXT("pain_severe"));
		Schedule(Follow, BRVoiceData::Cat(Follow).Priority, static_cast<float>(BRVoiceData::Rand(BRVoiceData::GCfg.FollowMinS, BRVoiceData::GCfg.FollowMaxS)), true);
	}
	NextAmbientAt = LastWoundAt + BRVoiceData::Rand(BRVoiceData::GCfg.AmbientMinS * 0.8, BRVoiceData::GCfg.AmbientMaxS);
	if (bLungWound && NextCoughAt < 0.0) { NextCoughAt = LastWoundAt + BRVoiceData::Rand(3.0, 8.0); }
	if (BRVoiceData::GCfg.bLog)
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s wound #%d %.0f J struct=%d art=%d organ=%d lung=%d bone=%d -> severity %.2f: %s%s%s"), *GetNameSafe(GetOwner()), Wd.Id,
		       Wd.DepositedJ, Wd.bStructural ? 1 : 0, bArterial ? 1 : 0, bOrgan ? 1 : 0, bLung ? 1 : 0, Wd.bBoneStrike ? 1 : 0, Sev, *Imm.ToString(),
		       Follow.IsNone() ? TEXT("") : TEXT(" then "), Follow.IsNone() ? TEXT("") : *Follow.ToString());
	}
}

void UBRVoiceComponent::HandleIncap(FName Cause, bool bInstant)
{
	// no silencing here: a CNS wound already silenced in HandleWound; a lower-cord "cns" incap leaves the person awake and
	// vocal; unconsciousness is gated through Vitals.State
	UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s incap %s%s%s"), *GetNameSafe(GetOwner()), *Cause.ToString(), bInstant ? TEXT(" (instant)") : TEXT(""),
	       bSilenced ? TEXT(" -> silent") : TEXT(""));
}

void UBRVoiceComponent::HandleDeath()
{
	bDead = true;
	Pending.Reset();
	if (bSpeaking && Current.Category != TEXT("agonal"))
	{
		StopSpeaking();
	}
	UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s death -> silent"), *GetNameSafe(GetOwner()));
}

void UBRVoiceComponent::HandleStateChanged(EBRHumanState Old, EBRHumanState New)
{
	BrainState = New;
	const UWorld* W = GetWorld();
	if (!W || !BRVoiceData::GCfg.bStateLines) { return; }
	if (const BRVoiceData::FStateCfg* S = BRVoiceData::GCfg.States.Find(static_cast<uint8>(New)))
	{
		if (!S->Cat.IsNone())
		{
			// human reaction latency before speaking
			Schedule(S->Cat, S->Prio, static_cast<float>(BRVoiceData::Rand(0.15, 0.45)), false);
		}
		NextStateRepeatAt = S->RepMax > 0.f ? W->GetTimeSeconds() + BRVoiceData::Rand(S->RepMin, S->RepMax) : -1.0;
	}
	else
	{
		NextStateRepeatAt = -1.0;
	}
	if (BRVoiceData::GCfg.bLog)
	{
		UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s state %s -> %s"), *GetNameSafe(GetOwner()), BRVoiceData::StateName(Old), BRVoiceData::StateName(New));
	}
}

// ─── tick ────────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRVoiceComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const double T0 = FPlatformTime::Seconds();
	BRVoiceData::Ensure();
	const UWorld* W = GetWorld();
	if (!W) { return; }
	const double Now = W->GetTimeSeconds();
	if (UBRHumanBrainComponent* B = Brain.Get())
	{
		BrainState = B->GetState();
	}
	// line finished (audio clock when there is audio, else the line's duration: headless runs)
	if (bSpeaking)
	{
		const UAudioComponent* A = Audio.Get();
		const bool bAudioDone = Audio.IsValid() ? (!A->IsPlaying() && Now - StartedAt > 0.15) : (Now >= EndsAt);
		if (bAudioDone || Now >= EndsAt + 0.5)
		{
			bSpeaking = false;
			CurrentPriority = 0.f;
			LastLineEnd = Now;
			BreathGap = static_cast<float>(BRVoiceData::Rand(BRVoiceData::GCfg.BreathGapMin, BRVoiceData::GCfg.BreathGapMax));
		}
	}
	// consciousness: losing it stops everything but agonal sounds
	const int32 Lvl = ConsciousnessLevel();
	if (Lvl != LastConsciousness)
	{
		if (Lvl >= 2 && bSpeaking && !(BRVoiceData::Cat(Current.Category).StateMask & (1 << FMath::Min(Lvl, 2))))
		{
			StopSpeaking();
		}
		if (Lvl >= 2)
		{
			Pending.RemoveAll([Lvl](const FPendingSay& P) { return !(BRVoiceData::Cat(P.Category).StateMask & (1 << FMath::Min(Lvl, 2))); });
			NextAgonalAt = Now + BRVoiceData::Rand(1.5, 4.0);
		}
		if (BRVoiceData::GCfg.bLog)
		{
			UE_LOG(LogBRVoice, Log, TEXT("BRVOICE %s consciousness %d -> %d"), *GetNameSafe(GetOwner()), LastConsciousness, Lvl);
		}
		// woke up again (a CNS knock-out that was not fatal: WOUND's WakeAfterS) -> voice comes back
		if (bSilenced && !bDead && Lvl == 0 && LastConsciousness >= 2)
		{
			bSilenced = false;
		}
		LastConsciousness = Lvl;
	}
	// due reactions / scheduled lines (in time order)
	if (Pending.Num() > 0)
	{
		Pending.Sort([](const FPendingSay& A, const FPendingSay& B) { return A.At < B.At; });
		while (Pending.Num() > 0 && Pending[0].At <= Now)
		{
			const FPendingSay P = Pending[0];
			Pending.RemoveAt(0);
			Say(P.Category, P.Priority);
		}
	}
	if (!bDead && !bSilenced)
	{
		UpdateAmbient(Now);
		UpdateBreathing(Now);
	}
	++BRVoiceData::GTicks;
	BRVoiceData::GTickS += FPlatformTime::Seconds() - T0;
}

void UBRVoiceComponent::UpdateAmbient(double Now)
{
	const int32 Lvl = ConsciousnessLevel();
	// breathing (priority ~0.1) never blocks a moan / cry / call: those cut in (Say fades the breath out)
	const bool bFree = !bSpeaking || CurrentPriority <= 0.15f;
	if (Lvl >= 2 || !bFree || Pending.Num() > 0) { return; }
	const bool bPause = bSpeaking || Now - LastLineEnd > 0.6;
	// brain-state fallback repeats (plead again, keep surrendering ...)
	if (BRVoiceData::GCfg.bStateLines && NextStateRepeatAt > 0.0 && Now >= NextStateRepeatAt)
	{
		if (const BRVoiceData::FStateCfg* S = BRVoiceData::GCfg.States.Find(static_cast<uint8>(BrainState)))
		{
			if (!S->Cat.IsNone() && bPause) { Say(S->Cat, S->Prio * 0.9f); }
			NextStateRepeatAt = S->RepMax > 0.f ? Now + BRVoiceData::Rand(S->RepMin, S->RepMax) : -1.0;
		}
		else
		{
			NextStateRepeatAt = -1.0;
		}
	}
	// hurt and awake: moans, cries, calls for help between the breaths
	if (BRVoiceData::GCfg.bAmbient && WoundCount > 0 && NextAmbientAt > 0.0 && Now >= NextAmbientAt && (bSpeaking || Now - LastLineEnd > 0.8))
	{
		const ABRHumanTarget* H = Target();
		const int32 Shock = H ? H->Vitals.ShockClass : 0;
		FName C = NAME_None;
		const float R = FMath::FRand();
		if (Lvl == 1 || Shock >= 3)
		{
			C = R < 0.75f ? FName(TEXT("dying")) : FName(TEXT("call_help"));   // weak moans, a faint call
		}
		else if (WorstSeverity >= BRVoiceData::GCfg.FollowAt)
		{
			C = R < 0.3f ? FName(TEXT("call_help")) : R < 0.55f ? FName(TEXT("pain_severe")) : R < 0.8f ? FName(TEXT("dying")) : FName(TEXT("whimper"));
		}
		else
		{
			C = R < 0.35f ? FName(TEXT("call_help")) : NAME_None;   // light wound: mostly just breathing hard
		}
		if (!C.IsNone()) { Say(C, BRVoiceData::Cat(C).Priority * 0.8f); }
		NextAmbientAt = Now + BRVoiceData::Rand(BRVoiceData::GCfg.AmbientMinS, BRVoiceData::GCfg.AmbientMaxS) * (Lvl == 1 ? 1.5 : 1.0);
	}
}

void UBRVoiceComponent::UpdateBreathing(double Now)
{
	if (!BRVoiceData::GCfg.bBreathing) { return; }
	const ABRHumanTarget* H = Target();
	if (!H) { return; }
	const int32 Lvl = ConsciousnessLevel();
	if (Lvl >= 3) { return; }
	// a hit's grunt / cry is due: do not start a breath that it would cut 0.1 s later
	if (Pending.Num() > 0 || Now - LastWoundAt < 0.5) { return; }
	if (Lvl == 2)
	{
		// unconscious, alive: agonal gasps once the circulation is failing
		const bool bFailing = H->Vitals.MAPmmHg < BRVoiceData::GCfg.AgonalMapMmHg || H->Vitals.ShockClass >= 4;
		if (bFailing && !bSpeaking && NextAgonalAt > 0.0 && Now >= NextAgonalAt)
		{
			Say(TEXT("agonal"), BRVoiceData::Cat(TEXT("agonal")).Priority);
			NextAgonalAt = Now + BRVoiceData::Rand(BRVoiceData::GCfg.AgonalMinS, BRVoiceData::GCfg.AgonalMaxS);
		}
		return;
	}
	// cough (lung wound: blood in the airway)
	if (bLungWound && NextCoughAt > 0.0 && Now >= NextCoughAt && (!bSpeaking || CurrentPriority <= 0.15f))
	{
		Say(TEXT("cough_wet"), BRVoiceData::Cat(TEXT("cough_wet")).Priority);
		NextCoughAt = Now + BRVoiceData::Rand(BRVoiceData::GCfg.CoughMinS, BRVoiceData::GCfg.CoughMaxS);
		return;
	}
	float Exertion = 0.f, Fear = 0.f;
	if (const UBRHumanBrainComponent* B = Brain.Get())
	{
		Exertion = B->GetAffect().Exertion;
		Fear = B->GetAffect().Fear;
	}
	FName C = NAME_None;
	if (bLungWound) { C = TEXT("breath_wet"); }
	else if (H->Vitals.ShockClass >= BRVoiceData::GCfg.LaboredShock || (WoundCount > 0 && WorstSeverity >= BRVoiceData::GCfg.FollowAt)) { C = TEXT("breath_labored"); }
	else if (Exertion >= BRVoiceData::GCfg.ExertionHeavy || BrainState == EBRHumanState::Fleeing || Fear >= BRVoiceData::GCfg.FearHeavy || WoundCount > 0) { C = TEXT("breath_heavy"); }
	if (C.IsNone() || bSpeaking || Now - LastLineEnd < BreathGap) { return; }
	Say(C, BRVoiceData::Cat(C).Priority);
}

// ─── debug ───────────────────────────────────────────────────────────────────────────────────────────────────────────
FString UBRVoiceComponent::Describe() const
{
	const ABRHumanTarget* H = Target();
	return FString::Printf(TEXT("%s variant=%s voice=%s state=%s consc=%d wounds=%d sev=%.2f lung=%d silenced=%d dead=%d speaking=%s"),
	                       H ? *H->GetName() : TEXT("?"), H ? *H->GetVariant().ToString() : TEXT("?"), *VoiceId.ToString(), BRVoiceData::StateName(BrainState),
	                       ConsciousnessLevel(), WoundCount, WorstSeverity, bLungWound ? 1 : 0, bSilenced ? 1 : 0, bDead ? 1 : 0,
	                       bSpeaking ? *FString::Printf(TEXT("%s (%s, %.1f s)"), *Current.LineId.ToString(), *Current.Category.ToString(), GetPlaybackTime()) : TEXT("-"));
}

void UBRVoiceComponent::GetCostStats(int64& OutSays, int64& OutTicks, double& OutSayS, double& OutTickS, int32& OutActive)
{
	OutSays = BRVoiceData::GSays;
	OutTicks = BRVoiceData::GTicks;
	OutSayS = BRVoiceData::GSayS;
	OutTickS = BRVoiceData::GTickS;
	OutActive = 0;
	for (const TWeakObjectPtr<UBRVoiceComponent>& P : BRVoiceData::GLive)
	{
		if (P.IsValid() && P->IsSpeaking()) { ++OutActive; }
	}
}

namespace BRVoiceCmd
{
	/** Voice components in W, nearest to the player's view first. */
	TArray<UBRVoiceComponent*> Sorted(UWorld* W)
	{
		TArray<UBRVoiceComponent*> Out;
		if (!W) { return Out; }
		FVector Eye = FVector::ZeroVector;
		if (APlayerController* Pc = UGameplayStatics::GetPlayerController(W, 0))
		{
			FRotator R;
			Pc->GetPlayerViewPoint(Eye, R);
		}
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (UBRVoiceComponent* V = It->FindComponentByClass<UBRVoiceComponent>()) { Out.Add(V); }
		}
		Out.Sort([Eye](const UBRVoiceComponent& A, const UBRVoiceComponent& B)
		{
			return FVector::DistSquared(A.GetOwner()->GetActorLocation(), Eye) < FVector::DistSquared(B.GetOwner()->GetActorLocation(), Eye);
		});
		return Out;
	}

	TArray<UBRVoiceComponent*> Pick(UWorld* W, const TArray<FString>& Args)
	{
		TArray<UBRVoiceComponent*> All = Sorted(W);
		for (const FString& A : Args)
		{
			if (A.StartsWith(TEXT("target=")))
			{
				const FString V = A.Mid(7);
				if (V == TEXT("all")) { return All; }
				const int32 I = FCString::Atoi(*V);
				return All.IsValidIndex(I) ? TArray<UBRVoiceComponent*>{All[I]} : TArray<UBRVoiceComponent*>();
			}
		}
		return All.Num() > 0 ? TArray<UBRVoiceComponent*>{All[0]} : All;
	}

	float ArgF(const TArray<FString>& Args, const TCHAR* Key, float Def)
	{
		const FString K = FString(Key) + TEXT("=");
		for (const FString& A : Args) { if (A.StartsWith(K)) { return FCString::Atof(*A.Mid(K.Len())); } }
		return Def;
	}
}

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceSay(TEXT("br.voice.Say"),
	TEXT("br.voice.Say <category|line=<id>> [target=i|all] [prio=p] [force=1]: plays a voice line on the i-th nearest human (0 = nearest)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		if (Args.Num() == 0) { UE_LOG(LogBRVoice, Display, TEXT("BRVOICE usage: br.voice.Say <category|line=id> [target=i|all] [prio=p] [force=1]")); return; }
		BRVoiceData::Ensure();
		const float Prio = BRVoiceCmd::ArgF(Args, TEXT("prio"), 1.f);
		const bool bForce = BRVoiceCmd::ArgF(Args, TEXT("force"), 0.f) != 0.f;
		TArray<UBRVoiceComponent*> Ts = BRVoiceCmd::Pick(W, Args);
		if (Ts.Num() == 0) { UE_LOG(LogBRVoice, Display, TEXT("BRVOICE no human with a voice component")); return; }
		for (UBRVoiceComponent* V : Ts)
		{
			bool bOk = false;
			if (Args[0].StartsWith(TEXT("line=")))
			{
				bOk = V->SayLine(FName(*Args[0].Mid(5)), Prio);
			}
			else if (bForce)
			{
				V->StopSpeaking();
				bOk = V->Say(FName(*Args[0]), Prio);
			}
			else
			{
				bOk = V->Say(FName(*Args[0]), Prio);
			}
			UE_LOG(LogBRVoice, Display, TEXT("BRVOICE cmd Say %s -> %s: %s"), *Args[0], *GetNameSafe(V->GetOwner()), bOk ? TEXT("playing") : TEXT("suppressed"));
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceList(TEXT("br.voice.List"),
	TEXT("br.voice.List [voice]: voices, categories and line counts, and every human's voice state."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		BRVoiceData::Ensure();
		const FName Only = Args.Num() > 0 ? FName(*Args[0]) : NAME_None;
		TArray<FName> Voices;
		BRVoiceData::GDB.ByVoice.GetKeys(Voices);
		Voices.Sort(FNameLexicalLess());
		for (const FName& V : Voices)
		{
			if (!Only.IsNone() && V != Only) { continue; }
			FString S;
			int32 N = 0;
			TArray<FName> Cats;
			BRVoiceData::GDB.ByVoice[V].GetKeys(Cats);
			Cats.Sort(FNameLexicalLess());
			for (const FName& C : Cats)
			{
				const int32 K = BRVoiceData::GDB.ByVoice[V][C].Num();
				N += K;
				S += FString::Printf(TEXT(" %s:%d"), *C.ToString(), K);
			}
			UE_LOG(LogBRVoice, Display, TEXT("BRVOICE voice %s: %d lines |%s"), *V.ToString(), N, *S);
			if (!Only.IsNone())
			{
				for (const FName& C : Cats)
				{
					for (int32 I : BRVoiceData::GDB.ByVoice[V][C])
					{
						const BRVoiceData::FLine& L = BRVoiceData::GDB.Lines[I];
						UE_LOG(LogBRVoice, Display, TEXT("BRVOICE   %s %s %.2fs vis=%d env=%d '%s'"), *L.Id.ToString(), *L.Cat.ToString(), L.Dur, L.Vis.Num(), L.Env.Num(), *L.Text);
					}
				}
			}
		}
		const int32 Gl = BRVoiceData::GoreLevel(W);
		UE_LOG(LogBRVoice, Display, TEXT("BRVOICE %d lines total, gore level %d (mute %d categories)"), BRVoiceData::GDB.Lines.Num(), Gl,
		       BRVoiceData::GCfg.Mute.Contains(Gl) ? BRVoiceData::GCfg.Mute[Gl].Num() : 0);
		int32 I = 0;
		for (UBRVoiceComponent* V : BRVoiceCmd::Sorted(W))
		{
			UE_LOG(LogBRVoice, Display, TEXT("BRVOICE [%d] %s"), I++, *V->Describe());
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceStats(TEXT("br.voice.Stats"),
	TEXT("br.voice.Stats: game-thread cost (Say, tick) and active voices."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		int64 Says = 0, Ticks = 0;
		double SayS = 0.0, TickS = 0.0;
		int32 Active = 0;
		UBRVoiceComponent::GetCostStats(Says, Ticks, SayS, TickS, Active);
		UE_LOG(LogBRVoice, Display, TEXT("BRVOICE stats: components %d, speaking %d; Say calls %lld avg %.3f ms; ticks %lld avg %.4f ms (%.3f ms total)"),
		       BRVoiceData::GLive.Num(), Active, Says, Says ? SayS * 1000.0 / Says : 0.0, Ticks, Ticks ? TickS * 1000.0 / Ticks : 0.0, TickS * 1000.0);
		for (const auto& KV : BRVoiceData::GCfg.Atts)
		{
			UE_LOG(LogBRVoice, Display, TEXT("BRVOICE att %s: inner %.0f cm, falloff %.0f m, %.0f dB at max, LPF %.0f..%.0f m -> %.0f Hz"), *KV.Key.ToString(),
			       KV.Value.InnerCm, KV.Value.FalloffCm / 100.f, KV.Value.DbAtMax, KV.Value.LpfMinCm / 100.f, KV.Value.LpfMaxCm / 100.f, KV.Value.LpfHzAtMax);
		}
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceLog(TEXT("br.voice.Log"), TEXT("br.voice.Log 0|1: BRVOICE log lines."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		BRVoiceData::Ensure();
		BRVoiceData::GCfg.bLog = Args.Num() == 0 || FCString::Atoi(*Args[0]) != 0;
	}));

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceReload(TEXT("br.voice.Reload"), TEXT("br.voice.Reload: re-reads voice.json and voice_lines.json."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W) { BRVoiceData::Ensure(true); }));

static FAutoConsoleCommandWithWorldAndArgs GBRVoiceTest(TEXT("br.voice.Test"),
	TEXT("br.voice.Test [target=i|all] [gap=s]: plays one line of every category of that human's voice, gap seconds apart (log check)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* W)
	{
		BRVoiceData::Ensure();
		const float Gap = BRVoiceCmd::ArgF(Args, TEXT("gap"), 4.f);
		for (UBRVoiceComponent* V : BRVoiceCmd::Pick(W, Args))
		{
			const TMap<FName, TArray<int32>>* Cats = BRVoiceData::GDB.ByVoice.Find(V->GetVoiceId());
			if (!Cats) { continue; }
			TArray<FName> Keys;
			Cats->GetKeys(Keys);
			Keys.Sort(FNameLexicalLess());
			float D = 0.f;
			TWeakObjectPtr<UBRVoiceComponent> Wv = V;
			for (const FName& C : Keys)
			{
				FTimerHandle Th;
				W->GetTimerManager().SetTimer(Th, FTimerDelegate::CreateLambda([Wv, C]()
				{
					if (UBRVoiceComponent* Vc = Wv.Get())
					{
						Vc->StopSpeaking();
						const bool bOk = Vc->Say(C, 1.f);
						UE_LOG(LogBRVoice, Display, TEXT("BRVOICE test %s %s: %s"), *Vc->GetVoiceId().ToString(), *C.ToString(), bOk ? TEXT("playing") : TEXT("suppressed"));
					}
				}), FMath::Max(0.01f, D), false);
				D += Gap;
			}
		}
	}));
