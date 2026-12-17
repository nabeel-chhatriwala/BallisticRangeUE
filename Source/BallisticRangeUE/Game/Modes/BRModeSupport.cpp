#include "Game/Modes/BRModeSupport.h"

#include "AudioDevice.h"
#include "Data/BRGameData.h"
#include "Data/BRMapProfile.h"   // W14 CORE
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"   // W12 SWEEP
#include "Human/BRHumanTarget.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Sound/SoundWaveProcedural.h"
#include "Weapon/BRRangeTargets.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRMode, Log, All);

// W12 SWEEP: rollback switch of the key-H / mode-switch prop leak fix (see Despawn)
static TAutoConsoleVariable<int32> CVarBRModePropSweep(TEXT("br.mode.PropSweep"), 1,
	TEXT("W12 SWEEP: 1 (default) = mode props keep their tag through key-H respawns and a mode's end despawns all of them (no doubled / orphan humans after H + a mode switch); 0 = old behaviour."));
static const FName BRModePropTag(TEXT("BRModeProp"));
static TAutoConsoleVariable<int32> CVarBRModeHumanSpotClear(TEXT("br.mode.HumanSpotClear"), 1,
	TEXT("W12 SWEEP: 1 (default) = a mode placing a person first removes a spawned person already standing on that spot (no one spawned onto another one's head); 0 = old."));

namespace BRModes
{
FString FmtS(double S) { return FString::Printf(TEXT("%.2f s"), S); }
FString FmtM(double M) { return M >= 1000.0 ? FString::Printf(TEXT("%.2f km"), M / 1000.0) : FString::Printf(TEXT("%.0f m"), M); }
FBRHudLine Line(const FString& Label, const FString& Value, const FLinearColor& C, bool bBig)
{
	FBRHudLine L;
	L.Label = T(Label);
	L.Value = T(Value);
	L.Color = C;
	L.bBig = bBig;
	return L;
}

TSharedPtr<FJsonObject> LoadModeJson(const FString& File)
{
	struct FEntry { FDateTime Stamp; TSharedPtr<FJsonObject> Obj; };
	static TMap<FString, FEntry> Cache;
	const FString Path = BRData::Root() / TEXT("Modes") / File;
	const FDateTime Stamp = IFileManager::Get().GetTimeStamp(*Path);
	FEntry* E = Cache.Find(Path);
	if (E && E->Stamp == Stamp)
	{
		return E->Obj;
	}
	FString Err;
	TSharedPtr<FJsonObject> O = BRData::LoadJsonFile(Path, &Err);
	if (!O.IsValid())
	{
		UE_LOG(LogBRMode, Warning, TEXT("modes: %s: %s"), *Path, *Err);
	}
	Cache.Add(Path, FEntry{Stamp, O});
	return O;
}

FVector Station(UWorld* W)
{
	// W14 CORE: BRMap::FindBench (PlayerStartTag or actor tag "Bench", then the name; cooked-safe; loud on a campaign map without one)
	const APlayerStart* B = BRMap::FindBench(W);
	return B ? B->GetActorLocation() : FVector(0.0, 0.0, 100.0);
}

float GroundZ(UWorld* W, double X, double Y, float Fallback)
{
	if (!W)
	{
		return Fallback;
	}
	const double Z0 = Station(W).Z;
	FHitResult H;
	FCollisionQueryParams P(SCENE_QUERY_STAT(BRModeGround), false);
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		P.AddIgnoredActor(Pc->GetPawn());
	}
	if (W->LineTraceSingleByChannel(H, FVector(X, Y, Z0 + 300.0), FVector(X, Y, Z0 - 1500.0), ECC_Visibility, P))
	{
		return static_cast<float>(H.ImpactPoint.Z);
	}
	return Fallback;
}

void MovePlayer(UWorld* W, const FVector2D& Xy, float YawDeg, float PitchDeg)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	ACharacter* Ch = Pc ? Cast<ACharacter>(Pc->GetPawn()) : nullptr;
	if (!Ch)
	{
		return;
	}
	const FVector St = Station(W);
	double Z = St.Z;
	if (FVector2D::Distance(Xy, FVector2D(St.X, St.Y)) > 150.0)
	{
		const float Half = Ch->GetSimpleCollisionHalfHeight();
		Z = GroundZ(W, Xy.X, Xy.Y, static_cast<float>(St.Z - Half)) + Half + 2.0;
	}
	Ch->SetActorLocationAndRotation(FVector(Xy.X, Xy.Y, Z), FRotator(0.0, YawDeg, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (UCharacterMovementComponent* Cm = Ch->GetCharacterMovement())
	{
		Cm->Velocity = FVector::ZeroVector;
	}
	Pc->SetControlRotation(FRotator(PitchDeg, YawDeg, 0.0));
}

FVector PlayerEye(UWorld* W)
{
	APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr;
	FVector L;
	FRotator R;
	if (Pc)
	{
		Pc->GetPlayerViewPoint(L, R);
		return L;
	}
	return FVector::ZeroVector;
}

void PlayTone(UWorld* W, float Hz, float DurS, float Volume, bool bSquare)
{
	if (!W || FApp::IsUnattended() || !FApp::CanEverRender() || !GEngine || !GEngine->GetMainAudioDevice().IsValid())
	{
		return;
	}
	const int32 Rate = 22050;
	const int32 N = FMath::Max(16, static_cast<int32>(DurS * Rate));
	TArray<int16> Pcm;
	Pcm.SetNumUninitialized(N);
	for (int32 I = 0; I < N; ++I)
	{
		const float Ph = static_cast<float>(I) * Hz / Rate;
		float V = bSquare ? ((FMath::Frac(Ph) < 0.5f) ? 1.0f : -1.0f) * 0.45f : FMath::Sin(2.0f * PI * Ph) * 0.8f;
		const float Env = FMath::Min(1.0f, FMath::Min(I / 120.0f, (N - I) / 240.0f)) * (bSquare ? 1.0f : FMath::Exp(-3.0f * I / N));
		Pcm[I] = static_cast<int16>(FMath::Clamp(V * Env, -1.0f, 1.0f) * 30000.0f);
	}
	USoundWaveProcedural* S = NewObject<USoundWaveProcedural>(GetTransientPackage());
	S->SetSampleRate(Rate);
	S->NumChannels = 1;
	S->Duration = DurS;
	S->SoundGroup = SOUNDGROUP_Default;
	S->bLooping = false;
	S->QueueAudio(reinterpret_cast<const uint8*>(Pcm.GetData()), Pcm.Num() * sizeof(int16));
	UGameplayStatics::PlaySound2D(W, S, Volume);
}

// ─── occluders ──────────────────────────────────────────────────────────────────────────────────────────────────────
void CollectOccluders(UWorld* W, bool bLayout, TArray<FOccluder>& Out)
{
	if (!W)
	{
		return;
	}
	if (UBRTargetSubsystem* Ts = W->GetSubsystem<UBRTargetSubsystem>())
	{
		Ts->BindTargets();
		for (const UBRTargetSubsystem::FTarget& T : Ts->GetTargets())
		{
			Out.Add({FVector2D(T.CenterCm.X, T.CenterCm.Y), FMath::Max(T.W, T.H) * 50.0f});
		}
	}
	if (bLayout)
	{
		for (const BRData::FPlacement& Pl : BRData::Layout())
		{
			const FString Id = Pl.Id.ToString();
			float R = 40.0f;
			if (Id.Contains(TEXT("table"))) R = 80.0f;
			else if (Id.Contains(TEXT("melon"))) R = 22.0f;
			else if (Id.StartsWith(TEXT("human"))) R = 35.0f;
			else if (Id.StartsWith(TEXT("bet"))) R = 25.0f;
			Out.Add({FVector2D(Pl.PosCm.X, Pl.PosCm.Y), R});
		}
	}
}

bool Blocks(const FVector2D& S, const FOccluder& A, const FOccluder& B, float Margin)
{
	if (FVector2D::Distance(A.P, B.P) < A.R + B.R)
	{
		return true;
	}
	const FVector2D Da = A.P - S, Db = B.P - S;
	const double dA = FMath::Max(1.0, Da.Size()), dB = FMath::Max(1.0, Db.Size());
	double Dth = FMath::Atan2(Da.Y, Da.X) - FMath::Atan2(Db.Y, Db.X);
	Dth = FMath::Abs(FMath::Atan2(FMath::Sin(Dth), FMath::Cos(Dth)));
	const double Ha = FMath::Atan(A.R / dA), Hb = FMath::Atan(B.R / dB);
	return Dth < (Ha + Hb) * Margin;
}

bool Free(const FVector2D& S, const FOccluder& C, const TArray<FOccluder>& Existing)
{
	for (const FOccluder& E : Existing)
	{
		if (Blocks(S, C, E))
		{
			return false;
		}
	}
	return true;
}

FVector2D FormationPoint(const FVector2D& S, float BearingDeg, const FFormationItem& It)
{
	const double B = FMath::DegreesToRadians(BearingDeg);
	const FVector2D Fwd(FMath::Cos(B), FMath::Sin(B)), Right(-FMath::Sin(B), FMath::Cos(B));
	return S + Fwd * (It.DistM * 100.0) + Right * (It.LateralM * 100.0);
}

bool FindFormation(const FVector2D& S, const TArray<FFormationItem>& Items, const TArray<FOccluder>& Existing, float PreferDeg, float& OutBearing, float StepDeg, float MaxDeg)
{
	OutBearing = PreferDeg;
	const int32 Steps = static_cast<int32>(2.0f * MaxDeg / StepDeg) + 1;
	for (int32 K = 0; K < Steps; ++K)
	{
		const int32 Half = (K + 1) / 2;
		const float B = PreferDeg + ((K & 1) ? 1.0f : -1.0f) * Half * StepDeg * (K == 0 ? 0.0f : 1.0f);
		if (FMath::Abs(B) > 85.0f)
		{
			continue;
		}
		TArray<FOccluder> Placed;
		bool bOk = true;
		for (const FFormationItem& It : Items)
		{
			const FOccluder C{FormationPoint(S, B, It), It.RadiusCm};
			if (!Free(S, C, Existing) || !Free(S, C, Placed))
			{
				bOk = false;
				break;
			}
			Placed.Add(C);
		}
		if (bOk)
		{
			OutBearing = B;
			return true;
		}
	}
	return false;
}

// ─── spawning ───────────────────────────────────────────────────────────────────────────────────────────────────────
AActor* SpawnObj(UWorld* W, FName Id, const FVector& PosCm, float YawDeg, bool bSnap, const FRotator* FullRot, const TSharedPtr<FJsonObject>& Over)
{
	UBRSpawnSubsystem* Sp = W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	if (!Sp)
	{
		return nullptr;
	}
	FString Info;
	if (CVarBRModeHumanSpotClear.GetValueOnGameThread() != 0 && Id.ToString().StartsWith(TEXT("human")))
	{
		// W12 SWEEP: a person spawned where a spawned person already stands lands on that one's head (the ground snap hits the
		// head): seen as 12 people, 2-6 of them standing on the others at Z 135-165 cm, after the user's "revive all humans" ask
		// (its script re-spawned the people as plain spawns) + a Free Range restart. One person per spot: the occupant goes.
		TArray<AActor*> Occupants;
		for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
		{
			if (IsValid(*It) && It->ActorHasTag(TEXT("BRSpawned")) && FVector::Dist2D(It->GetActorLocation(), PosCm) < 60.0)
			{
				Occupants.Add(*It);
			}
		}
		for (AActor* Oc : Occupants)
		{
			UE_LOG(LogBRMode, Display, TEXT("modes: W12 SWEEP %s already stands on the spot of the new %s: removed"), *Oc->GetName(), *Id.ToString());
			Sp->DespawnActor(Oc, true);
		}
	}
	// W12 SWEEP: the mode tag rides in the spawn overrides (merged with the spec's own "tags": arrays replace on merge), so the
	// actor key H re-creates from the spawn record (UBRSpawnSubsystem::ResetAll) still carries it and Despawn() finds it
	TSharedPtr<FJsonObject> Ov = Over;
	if (CVarBRModePropSweep.GetValueOnGameThread() != 0)
	{
		Ov = MakeShared<FJsonObject>();
		if (Over.IsValid())
		{
			Ov->Values = Over->Values;
		}
		TArray<TSharedPtr<FJsonValue>> Tags;
		const TArray<TSharedPtr<FJsonValue>>* Src = nullptr;
		const FBRSpawnDef* Def = BRData::FindSpawnable(Id);
		if ((Over.IsValid() && Over->TryGetArrayField(TEXT("tags"), Src)) || (Def && Def->Json.IsValid() && Def->Json->TryGetArrayField(TEXT("tags"), Src)))
		{
			Tags = *Src;
		}
		Tags.Add(MakeShared<FJsonValueString>(BRModePropTag.ToString()));
		Ov->SetArrayField(TEXT("tags"), Tags);
	}
	AActor* A = Sp->Spawn(Id, FTransform(FullRot ? *FullRot : FRotator(0.0, YawDeg, 0.0), PosCm), Ov, bSnap, false, &Info);
	if (!A)
	{
		UE_LOG(LogBRMode, Warning, TEXT("modes: spawn %s failed: %s"), *Id.ToString(), *Info);
		return nullptr;
	}
	A->Tags.AddUnique(BRModePropTag);
	return A;
}

void Despawn(UWorld* W, TArray<TWeakObjectPtr<AActor>>& List)
{
	UBRSpawnSubsystem* Sp = W ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	for (const TWeakObjectPtr<AActor>& A : List)
	{
		if (AActor* Ac = A.Get())
		{
			if (Sp)
			{
				Sp->DespawnActor(Ac, true);
			}
			else
			{
				Ac->Destroy();
			}
		}
	}
	List.Reset();
	// W12 SWEEP: key H replaces every spawned actor (new actors from the spawn records), so after an H the weak pointers above
	// were stale: the mode's props / humans and their spawn records stayed behind, came back on every reset in the next mode,
	// and Free Range's next start added its 6 humans again (standing on the old ones' heads). One mode is active at a time:
	// every remaining spawned mode prop goes, with its record. Rollback: br.mode.PropSweep 0.
	if (Sp && W && CVarBRModePropSweep.GetValueOnGameThread() != 0)
	{
		int32 N = 0;
		for (TActorIterator<AActor> It(W); It; ++It)
		{
			AActor* Ac = *It;
			if (IsValid(Ac) && Ac->ActorHasTag(BRModePropTag) && Ac->ActorHasTag(TEXT("BRSpawned")))
			{
				Sp->DespawnActor(Ac, true);
				++N;
			}
		}
		if (N > 0)
		{
			UE_LOG(LogBRMode, Display, TEXT("modes: W12 SWEEP despawned %d mode props a key-H respawn had replaced"), N);
		}
	}
}

void ResolveHumanStacks(UWorld* W)
{
	if (!W || CVarBRModeHumanSpotClear.GetValueOnGameThread() == 0)
	{
		return;
	}
	static double NextT = 0.0;
	static TWeakObjectPtr<UWorld> NextW;   // W14 CORE: per world (world time restarts at 0 after a map travel)
	if (NextW.Get() != W)
	{
		NextW = W;
		NextT = 0.0;
	}
	const double Now = W->GetTimeSeconds();
	if (Now < NextT && Now > NextT - 1.0)
	{
		return;
	}
	NextT = Now + 0.25;
	TArray<ABRHumanTarget*, TInlineAllocator<16>> ModeH, Fresh;
	for (TActorIterator<ABRHumanTarget> It(W); It; ++It)
	{
		ABRHumanTarget* H = *It;
		if (!IsValid(H) || !H->ActorHasTag(TEXT("BRSpawned")))
		{
			continue;
		}
		if (H->ActorHasTag(BRModePropTag))
		{
			ModeH.Add(H);
		}
		else if (H->GetGameTimeSinceCreation() < 3.0f)
		{
			Fresh.Add(H);
		}
	}
	UBRSpawnSubsystem* Sp = Fresh.Num() > 0 && ModeH.Num() > 0 ? W->GetSubsystem<UBRSpawnSubsystem>() : nullptr;
	if (!Sp)
	{
		return;
	}
	for (ABRHumanTarget* F : Fresh)
	{
		for (const ABRHumanTarget* M : ModeH)
		{
			if (FVector::Dist2D(F->GetActorLocation(), M->GetActorLocation()) < 60.0)
			{
				UE_LOG(LogBRMode, Display, TEXT("modes: W12 SWEEP %s was spawned on the spot of the mode's %s (stacked on its head): removed"), *F->GetName(), *M->GetName());
				Sp->DespawnActor(F, true);
				break;
			}
		}
	}
}

FName HumanSpawnId(const FString& V, int32 I)
{
	static const TCHAR* Mixed[] = {TEXT("m01"), TEXT("f01"), TEXT("m02"), TEXT("f02"), TEXT("m03"), TEXT("f03"), TEXT("m04")};
	static const TCHAR* Male[] = {TEXT("m01"), TEXT("m02"), TEXT("m03"), TEXT("m04")};
	static const TCHAR* Female[] = {TEXT("f01"), TEXT("f02"), TEXT("f03")};
	FString Var;
	if (V == TEXT("male")) Var = Male[I % 4];
	else if (V == TEXT("female")) Var = Female[I % 3];
	else if (V.IsEmpty() || V == TEXT("mixed")) Var = Mixed[I % 7];
	else Var = V;
	return Var.StartsWith(TEXT("human_")) ? FName(*Var) : FName(*(TEXT("human_") + Var));
}

// ─── humans ────────────────────────────────────────────────────────────────────────────────────────────────────────
TArray<FBRModeOption> HumanOptionList()
{
	TArray<FBRModeOption> O;
	auto Add = [&O](const TCHAR* Key, const TCHAR* Label, TArray<FString> Vals, TArray<FString> Labs, int32 Def, const TCHAR* Help)
	{
		FBRModeOption Op;
		Op.Key = FName(Key);
		Op.Label = T(Label);
		Op.Values = MoveTemp(Vals);
		for (const FString& L : Labs) Op.Labels.Add(T(L));
		Op.Default = Def;
		Op.Help = T(Help);
		O.Add(MoveTemp(Op));
	};
	TArray<FString> Counts;
	for (int32 I = 0; I <= 12; ++I) Counts.Add(FString::FromInt(I));
	Add(TEXT("count"), TEXT("Humans"), Counts, Counts, 6, TEXT("Number of human targets (0-12). 0 clears them."));
	Add(TEXT("band"), TEXT("Distance"), {TEXT("7-15"), TEXT("15-30"), TEXT("30-100"), TEXT("mixed")}, {TEXT("7-15 m"), TEXT("15-30 m"), TEXT("30-100 m"), TEXT("Mixed 7-60 m")}, 3, TEXT("Distance band from the bench."));
	Add(TEXT("variants"), TEXT("Variants"), {TEXT("mixed"), TEXT("male"), TEXT("female"), TEXT("m01"), TEXT("m02"), TEXT("m03"), TEXT("m04"), TEXT("f01"), TEXT("f02"), TEXT("f03")},
	    {TEXT("Mixed"), TEXT("Male"), TEXT("Female"), TEXT("Male 1"), TEXT("Male 2"), TEXT("Male 3"), TEXT("Male 4"), TEXT("Female 1"), TEXT("Female 2"), TEXT("Female 3")}, 0, TEXT("Generated fictional adults."));
	Add(TEXT("arrangement"), TEXT("Arrangement"), {TEXT("row"), TEXT("staggered"), TEXT("random")}, {TEXT("Row"), TEXT("Staggered"), TEXT("Random lanes")}, 1, TEXT("Lanes keep every target visible from the bench."));
	return O;
}

void PlanHumans(UWorld* W, const TMap<FName, FString>& Opts, bool bAvoidLayout, TArray<FHumanSpot>& Out)
{
	auto Get = [&Opts](const TCHAR* K, const TCHAR* D) { const FString* V = Opts.Find(FName(K)); return V ? *V : FString(D); };
	const int32 Count = FMath::Clamp(FCString::Atoi(*Get(TEXT("count"), TEXT("6"))), 0, 12);
	const FString Band = Get(TEXT("band"), TEXT("mixed")), Var = Get(TEXT("variants"), TEXT("mixed")), Arr = Get(TEXT("arrangement"), TEXT("staggered"));
	const FString SeedS = Get(TEXT("seed"), TEXT(""));
	FRandomStream Rng(SeedS.IsEmpty() ? static_cast<int32>(FDateTime::Now().GetTicks() & 0x7fffffff) : FCString::Atoi(*SeedS));
	float D0 = 7.0f, D1 = 60.0f;
	if (Band == TEXT("7-15")) { D0 = 7.0f; D1 = 15.0f; }
	else if (Band == TEXT("15-30")) { D0 = 15.0f; D1 = 30.0f; }
	else if (Band == TEXT("30-100")) { D0 = 30.0f; D1 = 100.0f; }
	const FVector St = Station(W);
	const FVector2D S(St.X, St.Y);
	TArray<FOccluder> Occ;
	CollectOccluders(W, bAvoidLayout, Occ);
	float Prev = Arr == TEXT("row") ? 12.0f : 10.0f;
	for (int32 I = 0; I < Count; ++I)
	{
		float Dist;
		if (Arr == TEXT("row"))
		{
			Dist = Band == TEXT("mixed") ? 20.0f : FMath::Sqrt(D0 * D1);
		}
		else if (Arr == TEXT("staggered"))
		{
			Dist = (I & 1) ? D0 + (D1 - D0) * 0.7f : D0 + (D1 - D0) * 0.3f;
			if (Band == TEXT("mixed")) { Dist = D0 * FMath::Pow(D1 / D0, (I + 0.5f) / FMath::Max(1, Count)); }
		}
		else
		{
			Dist = Rng.FRandRange(D0, D1);
		}
		const FFormationItem It{Dist, 0.0f, 35.0f};
		float Pref = Arr == TEXT("random") ? Rng.FRandRange(-45.0f, 45.0f) : Prev + FMath::RadiansToDegrees(1.5f / Dist);
		float B = 0.0f;
		if (!FindFormation(S, {It}, Occ, Pref, B, 0.5f, 75.0f))
		{
			UE_LOG(LogBRMode, Warning, TEXT("modes: no free lane for human %d at %.0f m"), I, Dist);
			continue;
		}
		Prev = B;
		const FVector2D P = FormationPoint(S, B, It);
		Occ.Add({P, 35.0f});
		FHumanSpot Sp;
		Sp.Pos = P;
		Sp.DistM = Dist;
		Sp.YawDeg = 180.0f + FMath::RadiansToDegrees(FMath::Atan2(P.Y - S.Y, P.X - S.X));
		Sp.SpawnId = HumanSpawnId(Var, I);
		Out.Add(Sp);
	}
}

ABRHumanTarget* SpawnHuman(UWorld* W, const FHumanSpot& Spot, TArray<TWeakObjectPtr<AActor>>& Track)
{
	AActor* A = SpawnObj(W, Spot.SpawnId, FVector(Spot.Pos.X, Spot.Pos.Y, Station(W).Z), Spot.YawDeg, true);
	if (A)
	{
		Track.Add(A);
	}
	return Cast<ABRHumanTarget>(A);
}

// ─── scores ─────────────────────────────────────────────────────────────────────────────────────────────────────────
namespace
{
FString ScorePath() { return FPaths::ProjectSavedDir() / TEXT("BRData") / TEXT("scores.json"); }
TSharedPtr<FJsonObject> LoadScores()
{
	FString Txt;
	TSharedPtr<FJsonObject> O;
	if (FFileHelper::LoadFileToString(Txt, *ScorePath()))
	{
		TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Txt);
		FJsonSerializer::Deserialize(R, O);
	}
	if (!O.IsValid())
	{
		O = MakeShared<FJsonObject>();
	}
	if (!O->HasTypedField<EJson::Object>(TEXT("entries")))
	{
		O->SetObjectField(TEXT("entries"), MakeShared<FJsonObject>());
	}
	return O;
}
}

bool GetBest(const FString& Key, double& Best)
{
	TSharedPtr<FJsonObject> E = LoadScores()->GetObjectField(TEXT("entries"));
	const TSharedPtr<FJsonObject>* One = nullptr;
	if (E->TryGetObjectField(Key, One) && (*One)->HasField(TEXT("best")))
	{
		Best = (*One)->GetNumberField(TEXT("best"));
		return true;
	}
	return false;
}

bool RecordScore(const FString& Key, double Value, bool bHigher, double& Prev, bool& bHadPrev)
{
	TSharedPtr<FJsonObject> Root = LoadScores();
	TSharedPtr<FJsonObject> E = Root->GetObjectField(TEXT("entries"));
	TSharedPtr<FJsonObject> One;
	const TSharedPtr<FJsonObject>* Existing = nullptr;
	if (E->TryGetObjectField(Key, Existing))
	{
		One = *Existing;
	}
	else
	{
		One = MakeShared<FJsonObject>();
		E->SetObjectField(Key, One);
	}
	bHadPrev = One->HasField(TEXT("best"));
	Prev = bHadPrev ? One->GetNumberField(TEXT("best")) : 0.0;
	const bool bNew = !bHadPrev || (bHigher ? Value > Prev : Value < Prev);
	if (bNew)
	{
		One->SetNumberField(TEXT("best"), Value);
		One->SetStringField(TEXT("bestAt"), FDateTime::Now().ToIso8601());
	}
	One->SetNumberField(TEXT("runs"), (One->HasField(TEXT("runs")) ? One->GetIntegerField(TEXT("runs")) : 0) + 1);
	One->SetNumberField(TEXT("last"), Value);
	TArray<TSharedPtr<FJsonValue>> Hist;
	if (One->HasTypedField<EJson::Array>(TEXT("history")))
	{
		Hist = One->GetArrayField(TEXT("history"));
	}
	Hist.Add(MakeShared<FJsonValueNumber>(Value));
	while (Hist.Num() > 20) Hist.RemoveAt(0);
	One->SetArrayField(TEXT("history"), Hist);
	FString Out;
	TSharedRef<TJsonWriter<>> Wr = TJsonWriterFactory<>::Create(&Out);
	FJsonSerializer::Serialize(Root.ToSharedRef(), Wr);
	IFileManager::Get().MakeDirectory(*FPaths::GetPath(ScorePath()), true);
	FFileHelper::SaveStringToFile(Out, *ScorePath());
	return bNew;
}
}
