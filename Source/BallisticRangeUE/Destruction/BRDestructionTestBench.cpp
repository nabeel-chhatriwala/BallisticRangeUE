// BRDestructionTestBench.cpp — the Phase-0 destruction benchmark (agent QA, wave 2). See BRDestructionTest.h ("bench").
//
// Design: a case = reset the range (key H) -> spawn / pick the target -> camera -> quiet frames (baseline) -> a fixed shot
// programme -> end. Every executed action is logged as a command (commands.json); -BRBenchReplay=<file> replays exactly
// those commands (absolute muzzle / aim points, spawn transforms, blast positions), so a run is identical even if a later
// build resolves targets differently. Frames are recorded at FCoreDelegates::OnEndFrame (after the viewport draw that sets
// GGameThreadTime for the frame); harness frames (reset / spawn / camera / still + 2 after) are flagged, the harness's own
// CPU time is recorded per frame. Geometry latency: per shot, the first frame at whose end a DynamicMeshComponent at the
// hit point is new / changed (proxy, topology stamp, triangle / vertex count, visibility, or one of the 16 nearest
// vertices moved), or the target static mesh was hidden.
#include "Destruction/BRDestructionTest.h"

#include "Boom/BRBoomSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DynamicMeshComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Destruction/BRDestructionSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "LandscapeProxy.h"
#include "Math/RandomStream.h"
#include "Misc/CommandLine.h"
#include "Misc/CoreDelegates.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "RenderTimer.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshResources.h"
#include "UObject/UObjectIterator.h"
#include "Weapon/BRFxSubsystem.h"
#include "Weapon/BRShotSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRBench, Log, All);

namespace BRBenchImpl
{
using UE::Geometry::FDynamicMesh3;

float MuzzleV(const FString& Gun)
{
	if (Gun == TEXT("p17")) return 360.0f;
	if (Gun == TEXT("ar15")) return 990.0f;
	if (Gun == TEXT("m700")) return 790.0f;
	if (Gun == TEXT("m82")) return 860.0f;
	return 800.0f;
}

inline void Mix(uint64& H, uint64 X)
{
	H ^= X + 0x9e3779b97f4a7c15ull + (H << 6) + (H >> 2);
}

uint64 Sig(const UPrimitiveComponent* C)
{
	uint64 H = 1469598103934665603ull;
	Mix(H, static_cast<uint64>(reinterpret_cast<UPTRINT>(C->SceneProxy)));
	Mix(H, C->IsVisible() ? 1u : 0u);
	if (const UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(C))
	{
		if (const FDynamicMesh3* M = D->GetMesh())
		{
			Mix(H, static_cast<uint64>(M->TriangleCount()));
			Mix(H, static_cast<uint64>(M->VertexCount()));
			Mix(H, static_cast<uint64>(M->GetTopologyChangeStamp()));
		}
	}
	return H;
}

TArray<TSharedPtr<FJsonValue>> Arr(const FVector& V)
{
	return {MakeShared<FJsonValueNumber>(V.X), MakeShared<FJsonValueNumber>(V.Y), MakeShared<FJsonValueNumber>(V.Z)};
}

FVector ReadVec(const TSharedPtr<FJsonObject>& O, const TCHAR* K)
{
	const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
	if (O->TryGetArrayField(K, A) && A && A->Num() == 3)
	{
		return FVector((*A)[0]->AsNumber(), (*A)[1]->AsNumber(), (*A)[2]->AsNumber());
	}
	return FVector::ZeroVector;
}

FString J(const FString& S)
{
	return S.Replace(TEXT("\\"), TEXT("/")).Replace(TEXT("\""), TEXT("'"));
}

FString JVec(const FVector& V)
{
	return FString::Printf(TEXT("[%.2f, %.2f, %.2f]"), V.X, V.Y, V.Z);
}

bool NameHas(const FString& Name, const TArray<FString>& Keys)
{
	const FString L = Name.ToLower();
	for (const FString& K : Keys)
	{
		if (!K.IsEmpty() && L.Contains(K.ToLower()))
		{
			return true;
		}
	}
	return false;
}

const TCHAR* GGuns4[] = {TEXT("p17"), TEXT("ar15"), TEXT("m700"), TEXT("m82")};
}
using namespace BRBenchImpl;

// ─── frame recorder ─────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::BenchMarkHarness(int32 Frames)
{
	BenchHarnessUntil = FMath::Max<uint64>(BenchHarnessUntil, GFrameCounter + static_cast<uint64>(Frames));
}

void UBRDestructionTestSubsystem::OnBenchEndFrame()
{
	UWorld* W = GetWorld();
	if (!W || !bBench)
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	FBenchFrame Fr;
	Fr.F = GFrameCounter;
	Fr.T = W->GetTimeSeconds();
	Fr.WallMs = BenchLastWall > 0.0 ? static_cast<float>((T0 - BenchLastWall) * 1000.0) : 0.0f;
	BenchLastWall = T0;
	Fr.GtMs = static_cast<float>(FPlatformTime::ToMilliseconds(GGameThreadTime));
	Fr.RtMs = static_cast<float>(FPlatformTime::ToMilliseconds(GRenderThreadTime));
	Fr.WtMs = static_cast<float>(BenchTickAcc);
	BenchTickAcc = 0.0;
	Fr.Case = static_cast<int16>(BenchCur);
	Fr.Flags = static_cast<uint8>((GFrameCounter <= BenchHarnessUntil ? 1 : 0) | (bBenchShotFrame ? 2 : 0));
	if (bBenchShotFrame)
	{
		BenchMarkHarness(2);   // the readback can stall the next frames
	}
	bBenchShotFrame = false;

	// impact frames + geometry change detection for shots in flight
	bool bAnyPending = false;
	for (FShotLog& S : Shots)
	{
		if (S.Case < 0)
		{
			continue;
		}
		if (S.ImpactFrame == 0 && GFrameCounter > S.FireFrame && Fr.T >= S.ImpactT)
		{
			S.ImpactFrame = GFrameCounter;
		}
		if (S.bGeoPending)
		{
			if (GFrameCounter > S.FireFrame + 60 || (BenchCases.IsValidIndex(S.Case) && BenchCases[S.Case].EndFrame != 0))
			{
				S.bGeoPending = false;   // no visible geometry change within 60 frames / before the case ended (FX-only hit, clean pass)
			}
			else
			{
				bAnyPending = true;
			}
		}
	}
	if (bAnyPending)
	{
		TArray<UDynamicMeshComponent*> Near;
		for (TObjectIterator<UDynamicMeshComponent> It; It; ++It)
		{
			UDynamicMeshComponent* C = *It;
			if (C && C->GetWorld() == W && C->IsRegistered())
			{
				Near.Add(C);
			}
		}
		for (FShotLog& S : Shots)
		{
			if (!S.bGeoPending)
			{
				continue;
			}
			FString What;
			// 1) a snapshotted component changed (or its nearest vertices moved: in-place dents)
			for (const FShotLog::FGeoSnap& G : S.Snap)
			{
				const UPrimitiveComponent* C = G.C.Get();
				if (!C)
				{
					What = TEXT("destroyed");
					break;
				}
				if (Sig(C) != G.Sig)
				{
					What = C->IsVisible() ? TEXT("changed") : TEXT("hidden");
					break;
				}
				if (const UDynamicMeshComponent* D = Cast<UDynamicMeshComponent>(C))
				{
					if (const FDynamicMesh3* M = D->GetMesh())
					{
						for (int32 I = 0; I < G.Vids.Num() && What.IsEmpty(); ++I)
						{
							if (!M->IsVertex(G.Vids[I]) || FVector3d::DistSquared(M->GetVertex(G.Vids[I]), G.Pos[I]) > 0.0025)
							{
								What = TEXT("verts");
							}
						}
					}
				}
				if (!What.IsEmpty())
				{
					break;
				}
			}
			// 2) a new dynamic mesh at the hit point (conversion / pieces / shards)
			if (What.IsEmpty())
			{
				for (UDynamicMeshComponent* C : Near)
				{
					if (!C->IsVisible() || !C->SceneProxy || !C->Bounds.GetBox().ExpandBy(30.0).IsInside(S.To))
					{
						continue;
					}
					bool bKnown = false;
					for (const FShotLog::FGeoSnap& G : S.Snap)
					{
						bKnown |= G.C.Get() == C;
					}
					if (!bKnown)
					{
						What = TEXT("new");
						break;
					}
				}
			}
			if (!What.IsEmpty())
			{
				S.bGeoPending = false;
				S.GeoFrame = GFrameCounter;
				S.GeoT = Fr.T;
				S.GeoWhat = What;
			}
		}
	}
	BenchSampleScene(Fr);   // wave 3: GPU ms, governor, sampled pieces / awake / memory (BRDestructionTestW3.cpp)
	Fr.HarnessMs = static_cast<float>(BenchHarnessAcc + (FPlatformTime::Seconds() - T0) * 1000.0);
	BenchHarnessAcc = 0.0;
	BenchFrames.Add(Fr);
}

void UBRDestructionTestSubsystem::BenchSnap(FShotLog& S) const
{
	// the components at the aim point before the shot: visible static meshes (hidden later = replaced) + dynamic meshes
	// (signature + the 16 vertices nearest the aim point)
	UWorld* W = GetWorld();
	S.Snap.Reset();
	S.TrisNear = 0;
	const FVector P = S.To;
	for (TObjectIterator<UDynamicMeshComponent> It; It; ++It)
	{
		UDynamicMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->Bounds.GetBox().ExpandBy(30.0).IsInside(P))
		{
			continue;
		}
		FShotLog::FGeoSnap G;
		G.C = C;
		G.Sig = Sig(C);
		if (const UE::Geometry::FDynamicMesh3* M = C->GetMesh())
		{
			S.TrisNear += M->TriangleCount();
			const FTransform Xf = C->GetComponentTransform();
			const FVector3d L = FVector3d(Xf.InverseTransformPosition(P));
			TArray<TPair<double, int32>> Best;
			for (const int32 V : M->VertexIndicesItr())
			{
				const double D2 = FVector3d::DistSquared(M->GetVertex(V), L);
				if (Best.Num() < 16 || D2 < Best.Last().Key)
				{
					Best.Add(TPair<double, int32>(D2, V));
					Best.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
					if (Best.Num() > 16)
					{
						Best.Pop();
					}
				}
			}
			for (const TPair<double, int32>& B : Best)
			{
				G.Vids.Add(B.Value);
				G.Pos.Add(M->GetVertex(B.Value));
			}
		}
		S.Snap.Add(G);
	}
	if (BenchCases.IsValidIndex(S.Case))
	{
		const FBenchCase& Cs = BenchCases[S.Case];
		const FTarget* T = Targets.IsValidIndex(Cs.Target) ? &Targets[Cs.Target] : nullptr;
		if (T && T->Comp.IsValid() && T->Comp->IsVisible() && !T->Comp->IsA<UDynamicMeshComponent>())
		{
			FShotLog::FGeoSnap G;
			G.C = T->Comp.Get();
			G.Sig = Sig(T->Comp.Get());
			S.Snap.Add(G);
		}
		for (const TWeakObjectPtr<AActor>& A : Cs.Actors)
		{
			if (!A.IsValid())
			{
				continue;
			}
			TArray<UPrimitiveComponent*> Prims;
			A->GetComponents(Prims);
			for (UPrimitiveComponent* C : Prims)
			{
				if (C && C->IsVisible() && !C->IsA<UDynamicMeshComponent>() && C->Bounds.GetBox().ExpandBy(30.0).IsInside(P))
				{
					FShotLog::FGeoSnap G;
					G.C = C;
					G.Sig = Sig(C);
					S.Snap.Add(G);
				}
			}
		}
	}
}

int32 UBRDestructionTestSubsystem::BenchTrisNear(const FBox& Box) const
{
	int32 N = 0;
	if (!Box.IsValid)
	{
		return 0;
	}
	const FBox B = Box.ExpandBy(50.0);
	for (TObjectIterator<UDynamicMeshComponent> It; It; ++It)
	{
		const UDynamicMeshComponent* C = *It;
		if (C && C->GetWorld() == GetWorld() && C->IsRegistered() && C->IsVisible() && B.Intersect(C->Bounds.GetBox()))
		{
			if (const UE::Geometry::FDynamicMesh3* M = C->GetMesh())
			{
				N += M->TriangleCount();
			}
		}
	}
	return N;
}

// ─── command executor ───────────────────────────────────────────────────────────────────────────────────────────────
bool UBRDestructionTestSubsystem::BenchIsCaseTarget(int32 Ci, const FHitResult& Hit) const
{
	if (!BenchCases.IsValidIndex(Ci))
	{
		return false;
	}
	const FBenchCase& Cs = BenchCases[Ci];
	const AActor* A = Hit.GetActor();
	for (const TWeakObjectPtr<AActor>& Ca : Cs.Actors)
	{
		if (A && Ca.Get() == A)
		{
			return true;
		}
	}
	if (Targets.IsValidIndex(Cs.Target) && IsTargetHit(Targets[Cs.Target], Hit))
	{
		return true;
	}
	const UPrimitiveComponent* C = Hit.GetComponent();
	if (!C || !Cs.Box.IsValid || !Cs.Box.ExpandBy(10.0).IsInside(Hit.ImpactPoint))
	{
		return false;
	}
	if (C->IsA<UDynamicMeshComponent>())
	{
		return true;
	}
	FString N = C->GetName() + TEXT(" ") + (A ? A->GetName() : FString());
	if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C))
	{
		N += Sm->GetStaticMesh() ? TEXT(" ") + Sm->GetStaticMesh()->GetName() : FString();
	}
	return NameHas(N, Cs.Keys);
}

void UBRDestructionTestSubsystem::BenchExec(const FBenchCmd& C)
{
	UWorld* W = GetWorld();
	BenchCmds.Add(C);   // generation: the replay list; replay: re-logged (identical)
	if (BenchW3Exec(C))
	{
		return;   // wave-3 ops (perf / firepiece / scan / firemix / probe / census / statics)
	}
	FBenchCase* Cs = BenchCases.IsValidIndex(BenchCur) ? &BenchCases[BenchCur] : nullptr;
	UBRSpawnSubsystem* Sp = W->GetSubsystem<UBRSpawnSubsystem>();
	auto DespawnCase = [Sp](FBenchCase& K)
	{
		for (const TWeakObjectPtr<AActor>& A : K.Actors)
		{
			if (AActor* Ac = A.Get())
			{
				if (!Sp || !Sp->DespawnActor(Ac, true))
				{
					Ac->Destroy();
				}
			}
		}
		K.Actors.Reset();
	};
	if (C.Op == TEXT("case"))
	{
		if (Cs && Cs->EndFrame == 0)
		{
			Cs->EndFrame = GFrameCounter;
		}
		// replay: the case record is created here; generation: BenchNewCase made it already (same index)
		int32 Ci = INDEX_NONE;
		for (int32 I = 0; I < BenchCases.Num(); ++I)
		{
			if (BenchCases[I].Name == C.S1 && BenchCases[I].MeasureFrame == 0 && BenchCases[I].EndFrame == 0)
			{
				Ci = I;
				break;
			}
		}
		if (Ci == INDEX_NONE)
		{
			Ci = BenchNewCase(C.S1, C.S2);
		}
		BenchCur = Ci;
		bBenchMeasure = false;
		UE_LOG(LogBRBench, Display, TEXT("BRBENCH case %d %s (%s) frame %llu"), Ci, *C.S1, *C.S2, GFrameCounter);
		BenchMarkHarness();
	}
	else if (C.Op == TEXT("reset"))
	{
		for (FBenchCase& K : BenchCases)
		{
			DespawnCase(K);
		}
		if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>())
		{
			Sh->ResetRange();   // key H
		}
		if (UBRFxSubsystem* Fx = W->GetSubsystem<UBRFxSubsystem>())
		{
			Fx->ClearAll();
		}
		if (GEngine)
		{
			GEngine->ForceGarbageCollection(true);   // GC runs in this harness frame, not in a measured window (cases < 60 s)
		}
		BenchMarkHarness(4);
	}
	else if (C.Op == TEXT("spawn") && Cs && Sp)
	{
		TSharedPtr<FJsonObject> Ov;
		if (!C.S2.IsEmpty())
		{
			const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(C.S2);
			FJsonSerializer::Deserialize(R, Ov);
		}
		FString Info;
		AActor* A = Sp->Spawn(FName(*C.S1), FTransform(C.R, C.A), Ov, C.F > 0.5f, false, &Info);
		if (A)
		{
			if (Cs->Spot.IsZero())
			{
				Cs->Spot = C.A;   // wave 3 (replay): the case centre is where its first object stood
			}
			Cs->Actors.Add(A);
			Cs->Keys.AddUnique(A->GetName());
			Cs->Keys.AddUnique(A->GetActorNameOrLabel());
			TArray<UStaticMeshComponent*> Sms;
			A->GetComponents(Sms);
			for (const UStaticMeshComponent* Sm : Sms)
			{
				if (Sm && Sm->GetStaticMesh())
				{
					Cs->Keys.AddUnique(Sm->GetStaticMesh()->GetName());
				}
			}
			FVector O, E;
			A->GetActorBounds(true, O, E, false);
			Cs->Box += FBox(O - E, O + E);
		}
		else
		{
			Cs->Note += FString::Printf(TEXT("spawn %s failed: %s; "), *C.S1, *Info);
		}
		UE_LOG(LogBRBench, Display, TEXT("BRBENCH spawn %s -> %s | %s"), *C.S1, A ? *A->GetName() : TEXT("FAILED"), *Info);
		BenchMarkHarness();
	}
	else if (C.Op == TEXT("despawn") && Cs)
	{
		DespawnCase(*Cs);
		Cs->Box = FBox(ForceInit);
		BenchMarkHarness();
	}
	else if (C.Op == TEXT("camera"))
	{
		SetCamera(C.A, C.R, C.F > 1.0f ? C.F : 55.0f);
		BenchMarkHarness();
	}
	else if (C.Op == TEXT("target") && Cs)
	{
		// level target: keys + box (the replay has no component pointer; geometry / pre-trace use box + keys)
		TArray<FString> K;
		C.S1.ParseIntoArray(K, TEXT(","));
		for (const FString& S : K)
		{
			Cs->Keys.AddUnique(S);
		}
		if (C.A != C.B)
		{
			Cs->Box += FBox(C.A, C.B);
		}
	}
	else if (C.Op == TEXT("measure") && Cs)
	{
		Cs->MeasureFrame = GFrameCounter;
		Cs->TrisStart = BenchTrisNear(Cs->Box);
		bBenchMeasure = true;
	}
	else if (C.Op == TEXT("fire") && Cs)
	{
		BenchFireRaw(C.S1, C.A, C.B, C.S2, C.S3);
	}
	else if (C.Op == TEXT("blast") && Cs)
	{
		const double T0 = FPlatformTime::Seconds();
		if (UBRBoomSubsystem* B = W->GetSubsystem<UBRBoomSubsystem>())
		{
			B->Explode(C.A, C.F);
		}
		else if (UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
		{
			D->ApplyBlast(C.A, C.F);
		}
		Cs->BlastMs = (FPlatformTime::Seconds() - T0) * 1000.0;
		BenchHarnessAcc -= Cs->BlastMs;   // game work
		Cs->BlastFrame = GFrameCounter;
		Cs->BlastFrames.Add(GFrameCounter);
		Cs->BlastKg = C.F;
		UE_LOG(LogBRBench, Display, TEXT("BRBENCH blast %.2f kg at %s: %.1f ms (call)"), C.F, *C.A.ToString(), Cs->BlastMs);
	}
	else if (C.Op == TEXT("ccam"))
	{
		if (bBenchCloseups)
		{
			SetCamera(C.A, C.R, C.F > 1.0f ? C.F : 40.0f);
			BenchMarkHarness(3);
		}
	}
	else if (C.Op == TEXT("still") && Cs)
	{
		if (C.S2 == TEXT("closeup") ? bBenchCloseups : bBenchStills)
		{
			Screenshot(FString::Printf(TEXT("%02d_%s_%s"), BenchCur, *Cs->Name, *C.S1), Cs->Target);
		}
	}
	else if (C.Op == TEXT("end") && Cs)
	{
		Cs->EndFrame = GFrameCounter;
		Cs->TrisEnd = BenchTrisNear(Cs->Box);
		bBenchMeasure = false;
		UE_LOG(LogBRBench, Display, TEXT("BRBENCH end %s frame %llu tris %d -> %d"), *Cs->Name, GFrameCounter, Cs->TrisStart, Cs->TrisEnd);
		BenchWrite(false);
	}
}

int32 UBRDestructionTestSubsystem::BenchFireRaw(const FString& Gun, const FVector& From, const FVector& To, const FString& Label, const FString& Group)
{
	FBenchCase* Cs = BenchCases.IsValidIndex(BenchCur) ? &BenchCases[BenchCur] : nullptr;
	if (!Cs)
	{
		return -1;
	}
	FHitResult H;
	FString Pre = TEXT("clear");
	const FVector Dir = (To - From).GetSafeNormal();
	if (TraceTo(From, To + Dir * 30.0, H))
	{
		Pre = BenchIsCaseTarget(BenchCur, H) ? FString(TEXT("target")) : FString::Printf(TEXT("other:%s"), H.GetComponent() ? *H.GetComponent()->GetName() : TEXT("?"));
	}
	for (FShotLog& P : Shots)
	{
		if (P.Case == BenchCur && P.bGeoPending && P.FireFrame + 2 < GFrameCounter)
		{
			P.bGeoPending = false;
			P.GeoWhat = TEXT("cut");   // no change at the hit point before the next shot (clean pass / FX-only / still pending)
		}
	}
	FShotLog Tmp;
	Tmp.Case = BenchCur;
	Tmp.To = To;
	BenchSnap(Tmp);
	const double Tf = FPlatformTime::Seconds();
	const int32 Si = FireAt(Cs->Target, Gun, From, To, Label);
	BenchHarnessAcc -= (FPlatformTime::Seconds() - Tf) * 1000.0;   // UBRShotSubsystem::Fire is game work, not harness
	if (Shots.IsValidIndex(Si))
	{
		FShotLog& S = Shots[Si];
		S.Case = BenchCur;
		S.Group = Group;
		S.PreTrace = Pre;
		S.Snap = MoveTemp(Tmp.Snap);
		S.TrisNear = Tmp.TrisNear;
		S.FireFrame = GFrameCounter;
		S.ImpactT = S.FireT + FVector::Dist(From, To) / 100.0 / MuzzleV(Gun) * 1.03;
		S.bGeoPending = true;
	}
	return Si;
}

void UBRDestructionTestSubsystem::BenchGen(float Wait, TFunction<void(TArray<FBenchCmd>&)> Make, const FString& Label)
{
	At(Wait, [this, Wait, Make]()
	{
		TArray<FBenchCmd> Cmds;
		Make(Cmds);
		if (Cmds.Num() == 0)
		{
			FBenchCmd N;
			N.Op = TEXT("nop");   // keeps the replay's step timing identical
			Cmds.Add(N);
		}
		for (int32 I = 0; I < Cmds.Num(); ++I)
		{
			Cmds[I].Wait = I == 0 ? Wait : 0.0f;
			Cmds[I].bChain = I > 0;
			BenchExec(Cmds[I]);
		}
	}, Label);
}

int32 UBRDestructionTestSubsystem::BenchNewCase(const FString& Name, const FString& Kind)
{
	FTarget T;
	T.Name = Name;
	T.Suite = TEXT("bench");
	const int32 Ti = Targets.Add(T);
	FBenchCase Cs;
	Cs.Name = Name;
	Cs.Kind = Kind;
	Cs.Target = Ti;
	return BenchCases.Add(Cs);
}

// ─── target resolution (generation only) ────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::BenchAddAims(int32 Ci, int32 GridN, float GridStepCm)
{
	// 0-5: spread over the visible face (FXTEST offsets), 6..6+GridN-1: a grid around aim 0 (sustained fire); each re-traced
	// onto the PRISTINE surface now, so later shots of the case use the identical line (bursts go through the same hole)
	FBenchCase& Cs = BenchCases[Ci];
	FTarget& T = Targets[Cs.Target];
	Cs.Aims.SetNum(48);
	for (int32 K = 0; K < 6; ++K)
	{
		FVector P, N;
		Cs.Aims[K].bOk = ShotPoint(T, AimOnTarget(T, K), P, N);
		Cs.Aims[K].P = P;
		Cs.Aims[K].M = T.Muzzle;
	}
	const FVector F = (Cs.Aims[0].P - T.Muzzle).GetSafeNormal();
	const FVector R = FVector::CrossProduct(FVector::UpVector, F).GetSafeNormal();
	const FVector U = FVector::CrossProduct(F, R);
	const int32 Side = FMath::Max(1, FMath::CeilToInt(FMath::Sqrt(static_cast<float>(GridN))));
	for (int32 G = 0; G < GridN && 6 + G < 40; ++G)
	{
		const float X = (G % Side - (Side - 1) * 0.5f) * GridStepCm;
		const float Y = (G / Side - (Side - 1) * 0.5f) * GridStepCm;
		FVector P, N;
		FBenchAim& A = Cs.Aims[6 + G];
		A.bOk = ShotPoint(T, Cs.Aims[0].P + R * X + U * Y, P, N);
		A.P = P;
		A.M = T.Muzzle;
	}
}

bool UBRDestructionTestSubsystem::BenchResolveSpawned(int32 Ci)
{
	FBenchCase& Cs = BenchCases[Ci];
	FTarget& T = Targets[Cs.Target];
	AActor* A = Cs.Actors.Num() > 0 ? Cs.Actors[0].Get() : nullptr;
	if (!A)
	{
		return false;
	}
	FVector O, E;
	A->GetActorBounds(true, O, E, false);
	T.Actor = A;
	T.Comp = nullptr;
	T.Box = FBox(O - E, O + E);
	T.Center = T.Focus = O;
	T.Radius = FMath::Clamp(static_cast<float>(E.Size()), 10.0f, 300.0f);
	if (E.Z > 100.0f)
	{
		T.Focus.Z = T.Box.Min.Z + 110.0f;   // tall (trunk): chest height
		T.Radius = FMath::Clamp(static_cast<float>(FMath::Max(E.X, E.Y)) + 50.0f, 40.0f, 150.0f);
	}
	T.BenchDistM = FVector::Dist2D(O, BenchEye) / 100.0f;
	if (!FindView(T, 50.0f, 0.45f))
	{
		const FVector D2 = (O - BenchEye).GetSafeNormal2D();
		T.CamPos = O - D2 * FMath::Max(250.0f, T.Radius * 4.0f) + FVector(0, 0, 60.0f);
		T.CamRot = (O - T.CamPos).Rotation();
		T.Fov = 50.0f;
		T.Muzzle = T.CamPos + FVector(0, 0, -10.0f);
		T.Aim = O;
		Cs.Note += TEXT("no clear view (fallback camera); ");
	}
	Cs.Views = {FTransform(T.CamRot, T.CamPos)};
	Cs.ViewFov = {T.Fov};
	return true;
}

bool UBRDestructionTestSubsystem::BenchResolveLevel(int32 Ci, const TArray<FString>& Keys, float MaxDistMeters)
{
	UWorld* W = GetWorld();
	FBenchCase& Cs = BenchCases[Ci];
	FTarget& T = Targets[Cs.Target];
	struct FPick
	{
		UPrimitiveComponent* C = nullptr;
		int32 Item = INDEX_NONE;
		FBox Box = FBox(ForceInit);
		float D = 1e9f;
		FString Name;
		FString Mesh;
	};
	FPick Best;
	// wave 3: "!word" keys exclude names (tree stumps, fence posts), "#h<cm>" = minimum object height
	TArray<FString> Inc, Exc;
	float MinH = 0.0f;
	for (const FString& K : Keys)
	{
		if (K.StartsWith(TEXT("!")))
		{
			Exc.Add(K.Mid(1));
		}
		else if (K.StartsWith(TEXT("#h")))
		{
			MinH = FCString::Atof(*K.Mid(2));
		}
		else
		{
			Inc.Add(K);
		}
	}
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		UStaticMeshComponent* C = *It;
		if (!C || C->GetWorld() != W || !C->IsRegistered() || !C->GetStaticMesh() || !C->IsVisible() || !C->GetOwner())
		{
			continue;
		}
		if (C->GetCollisionEnabled() == ECollisionEnabled::NoCollision || C->GetCollisionResponseToChannel(ECC_Visibility) != ECR_Block)
		{
			continue;
		}
		const FString Mesh = C->GetStaticMesh()->GetName();
		const FString AllNames = Mesh + TEXT(" ") + C->GetOwner()->GetName() + TEXT(" ") + C->GetOwner()->GetActorNameOrLabel();
		if (!NameHas(AllNames, Inc) || (Exc.Num() > 0 && NameHas(AllNames, Exc)))
		{
			continue;
		}
		auto Consider = [&](const FBox& Box, int32 Item)
		{
			const FVector Ext = Box.GetExtent();
			if (Ext.GetMax() < 4.0f || FMath::Max(Ext.X, Ext.Y) > 1500.0f || Ext.Z * 2.0 < MinH)
			{
				return;
			}
			const float D = FVector::Dist2D(Box.GetCenter(), BenchEye) / 100.0f;
			if (D < 2.0f || D > MaxDistMeters || D >= Best.D)
			{
				return;
			}
			Best.C = C;
			Best.Item = Item;
			Best.Box = Box;
			Best.D = D;
			Best.Mesh = Mesh;
			Best.Name = FString::Printf(TEXT("%s.%s(%s)%s"), *C->GetOwner()->GetName(), *C->GetName(), *Mesh,
			                            Item == INDEX_NONE ? TEXT("") : *FString::Printf(TEXT("#%d"), Item));
		};
		if (UInstancedStaticMeshComponent* Ism = Cast<UInstancedStaticMeshComponent>(C))
		{
			const FBox Mb = C->GetStaticMesh()->GetBoundingBox();
			for (int32 I = 0; I < Ism->GetInstanceCount(); ++I)
			{
				FTransform Xf;
				if (Ism->GetInstanceTransform(I, Xf, true))
				{
					Consider(Mb.TransformBy(Xf), I);
				}
			}
		}
		else
		{
			Consider(C->Bounds.GetBox(), INDEX_NONE);
		}
	}
	if (!Best.C)
	{
		Cs.Note += FString::Printf(TEXT("no level object for %s within %.0f m; "), *FString::Join(Keys, TEXT("|")).Replace(TEXT("\""), TEXT("'")), MaxDistMeters);
		return false;
	}
	T.Comp = Best.C;
	T.Actor = Best.C->GetOwner();
	T.Item = Best.Item;
	T.Name = Best.Name;
	T.Box = Best.Box;
	T.Center = T.Focus = Best.Box.GetCenter();
	T.Radius = FMath::Min(static_cast<float>(Best.Box.GetExtent().Size()), 300.0f);
	if (Best.Box.GetExtent().Z > 150.0f)
	{
		T.Focus.Z = Best.Box.Min.Z + 120.0f;
		T.Radius = FMath::Clamp(FMath::Min(T.Radius, static_cast<float>(FMath::Max(Best.Box.GetExtent().X, Best.Box.GetExtent().Y)) + 60.0f), 40.0f, 150.0f);
	}
	T.BenchDistM = Best.D;
	if (!FindView(T, 55.0f, 0.55f))
	{
		// big / enclosed objects (shed wall): camera 3 m off the box face nearest the bench, shooter 6 m off at 35 deg
		const FVector E = Best.Box.GetExtent();
		const FVector Nrm = E.X < E.Y ? FVector(FMath::Sign(BenchEye.X - T.Focus.X + 0.01), 0, 0) : FVector(0, FMath::Sign(BenchEye.Y - T.Focus.Y + 0.01), 0);
		bool bOk = false;
		for (const float Up : {0.0f, 60.0f, -40.0f})
		{
			const FVector Face = T.Focus + Nrm * (Nrm.X != 0.0 ? E.X : E.Y) + FVector(0, 0, Up);
			const FVector Cp = Face + Nrm * 300.0;
			FHitResult H;
			if (TraceTo(Cp, Face - Nrm * 30.0, H) && IsTargetHit(T, H))
			{
				T.CamPos = Cp;
				T.CamRot = (H.ImpactPoint - Cp).Rotation();
				T.Fov = 55.0f;
				T.Aim = H.ImpactPoint;
				T.AimN = H.ImpactNormal;
				T.Muzzle = Cp + FVector(0, 0, -10.0f);
				for (const float Sd : {35.0f, -35.0f, 20.0f, -20.0f})
				{
					const FVector Sv = FRotator(-5.0f, (-Nrm).Rotation().Yaw + Sd, 0.0f).Vector();
					const FVector M = H.ImpactPoint - Sv * 600.0;
					FHitResult Hs;
					if (TraceTo(M, H.ImpactPoint + Sv * 5.0, Hs) && IsTargetHit(T, Hs) && FVector::Dist(Hs.ImpactPoint, H.ImpactPoint) < 25.0)
					{
						T.Muzzle = M;
						break;
					}
				}
				bOk = true;
				break;
			}
		}
		if (!bOk)
		{
			// from the bench: the first point of the box visible from the bench eye
			const FVector Ext = Best.Box.GetExtent();
			for (const FVector& Rel : {FVector(0, 0, 0), FVector(0.25, 0.25, 0), FVector(-0.25, -0.25, 0), FVector(0.25, -0.25, 0.2), FVector(-0.25, 0.25, 0.2), FVector(0, 0, -0.25)})
			{
				const FVector G = Best.Box.GetCenter() + Rel * Ext * 2.0;
				FHitResult H;
				if (TraceTo(BenchEye, G + (G - BenchEye).GetSafeNormal() * 50.0, H) && IsTargetHit(T, H))
				{
					const FVector Back = (BenchEye - H.ImpactPoint).GetSafeNormal();
					T.CamPos = H.ImpactPoint + Back * FMath::Min(300.0, static_cast<double>(H.Distance) * 0.8);
					T.CamRot = (H.ImpactPoint - T.CamPos).Rotation();
					T.Fov = 55.0f;
					T.Aim = H.ImpactPoint;
					T.AimN = H.ImpactNormal;
					T.Muzzle = H.ImpactPoint + Back * FMath::Min(600.0, static_cast<double>(H.Distance) * 0.9) + FVector(0, 0, -10.0);
					bOk = true;
					break;
				}
			}
		}
		if (!bOk)
		{
			Cs.Note += FString::Printf(TEXT("no clear view of %s; "), *Best.Name);
			return false;
		}
		Cs.Note += TEXT("fallback camera; ");
	}
	Cs.Keys.Reset();   // match keys = the picked object's names (not the search words / exclusions)
	Cs.Keys.AddUnique(Best.Mesh);
	Cs.Keys.AddUnique(Best.C->GetOwner()->GetName());
	if (const UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
	{
		Cs.Keys.AddUnique(D->DescribeComponent(Best.C));
	}
	Cs.Box = Best.Box;
	Cs.Views = {FTransform(T.CamRot, T.CamPos)};
	Cs.ViewFov = {T.Fov};
	UE_LOG(LogBRBench, Display, TEXT("BRBENCH target %s: %s at %.1f m"), *Cs.Name, *Best.Name, Best.D);
	return true;
}

bool UBRDestructionTestSubsystem::BenchResolvePoles(int32 Ci, const FString& MeshKey, int32 NPoles)
{
	// flag poles (P_WindFlags_*): pole columns from the render vertices of every matching mesh (cells of the lowest vertices
	// spanning >= 150 cm); the poles of MeshKey's own mesh first (P_WindFlags_000), then the nearest others
	UWorld* W = GetWorld();
	FBenchCase& Cs = BenchCases[Ci];
	FTarget& T = Targets[Cs.Target];
	struct FPole { FVector Base; float H; float D; UStaticMeshComponent* C; bool bPrimary; };
	TArray<FPole> Poles;
	int32 NComps = 0;
	const FString Family = MeshKey.Left(MeshKey.Len() - 3);   // P_WindFlags_000 -> P_WindFlags_
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		UStaticMeshComponent* Pc = *It;
		if (!Pc || Pc->GetWorld() != W || !Pc->IsRegistered() || !Pc->GetStaticMesh() || !Pc->GetStaticMesh()->GetName().Contains(Family) || Pc->IsA<UInstancedStaticMeshComponent>())
		{
			continue;
		}
		const FStaticMeshRenderData* RD = Pc->GetStaticMesh()->GetRenderData();
		if (!RD || RD->LODResources.Num() == 0 || !RD->LODResources[0].VertexBuffers.PositionVertexBuffer.GetVertexData())
		{
			continue;
		}
		++NComps;
		const bool bPrimary = Pc->GetStaticMesh()->GetName().Contains(MeshKey);
		const FPositionVertexBuffer& Pos = RD->LODResources[0].VertexBuffers.PositionVertexBuffer;
		const FTransform Xf = Pc->GetComponentTransform();
		TMap<FIntPoint, FBox> Cells;
		for (uint32 I = 0; I < Pos.GetNumVertices(); ++I)
		{
			const FVector P = Xf.TransformPosition(FVector(Pos.VertexPosition(I)));
			Cells.FindOrAdd(FIntPoint(FMath::FloorToInt(P.X / 25.0), FMath::FloorToInt(P.Y / 25.0)), FBox(ForceInit)) += P;
		}
		for (const TPair<FIntPoint, FBox>& Cl : Cells)
		{
			const FBox& B = Cl.Value;
			if (B.Max.Z - B.Min.Z < 150.0)
			{
				continue;
			}
			const FVector Base(B.GetCenter().X, B.GetCenter().Y, B.Min.Z);
			bool bDup = false;
			for (const FPole& Q : Poles)
			{
				bDup |= FVector::Dist2D(Q.Base, Base) < 60.0;
			}
			if (!bDup)
			{
				Poles.Add({Base, static_cast<float>(B.Max.Z - B.Min.Z), static_cast<float>(FVector::Dist2D(Base, BenchEye)), Pc, bPrimary});
			}
		}
	}
	Poles.Sort([](const FPole& A, const FPole& B) { return A.bPrimary != B.bPrimary ? A.bPrimary : A.D < B.D; });
	Cs.Aims.SetNum(48);
	Cs.Box = FBox(ForceInit);
	int32 Got = 0;
	for (const FPole& Pl : Poles)
	{
		if (Got >= NPoles)
		{
			break;
		}
		UStaticMeshComponent* Pc = Pl.C;
		const FVector Aim0 = Pl.Base + FVector(0, 0, 130.0);
		const FVector ToBench = (BenchEye - Aim0).GetSafeNormal2D();
		bool bOk = false;
		for (float Yaw : {35.0f, -35.0f, 60.0f, -60.0f, 0.0f})
		{
			const FVector Dm = FRotator(0.0f, ToBench.Rotation().Yaw + Yaw, 0.0f).Vector();
			const FVector M = Aim0 + Dm * 800.0 + FVector(0, 0, 20.0);
			FHitResult H;
			if (TraceTo(M, Aim0 - Dm * 40.0, H) && H.GetComponent() == Pc && FVector::Dist2D(H.ImpactPoint, Aim0) < 40.0)
			{
				const FVector Dc = FRotator(0.0f, Dm.Rotation().Yaw + 80.0f, 0.0f).Vector();
				const FVector CamP = Aim0 + Dc * 450.0 + FVector(0, 0, 60.0);
				Cs.Aims[2 * Got].P = H.ImpactPoint;
				Cs.Aims[2 * Got].M = M;
				Cs.Aims[2 * Got].bOk = true;
				FHitResult H2;
				const FVector Aim1 = Aim0 + FVector(0, 0, 60.0);
				Cs.Aims[2 * Got + 1].bOk = TraceTo(M + FVector(0, 0, 60.0), Aim1 - Dm * 40.0, H2) && H2.GetComponent() == Pc;
				Cs.Aims[2 * Got + 1].P = Cs.Aims[2 * Got + 1].bOk ? FVector(H2.ImpactPoint) : Aim1;
				Cs.Aims[2 * Got + 1].M = M + FVector(0, 0, 60.0);
				Cs.Views.Add(FTransform((Aim0 + FVector(0, 0, 20.0) - CamP).Rotation(), CamP));
				Cs.ViewFov.Add(55.0f);
				Cs.Keys.AddUnique(Pc->GetStaticMesh()->GetName());
				Cs.Keys.AddUnique(Pc->GetOwner()->GetName());
				if (const UBRDestructionSubsystem* D = W->GetSubsystem<UBRDestructionSubsystem>())
				{
					Cs.Keys.AddUnique(D->DescribeComponent(Pc));
				}
				Cs.Box += Pc->Bounds.GetBox();
				if (Got == 0)
				{
					T.Comp = Pc;
					T.Actor = Pc->GetOwner();
					T.Box = Pc->Bounds.GetBox();
					T.Name = FString::Printf(TEXT("%s.%s(%s) +%d poles"), *Pc->GetOwner()->GetName(), *Pc->GetName(), *Pc->GetStaticMesh()->GetName(), NPoles - 1);
				}
				bOk = true;
				break;
			}
		}
		if (bOk)
		{
			UE_LOG(LogBRBench, Display, TEXT("BRBENCH pole %d: %s at %s (h %.0f cm, %d tris, %.1f m from the bench)"), Got, *Pc->GetStaticMesh()->GetName(), *Pl.Base.ToString(), Pl.H,
			       Pc->GetStaticMesh()->GetRenderData() ? Pc->GetStaticMesh()->GetRenderData()->LODResources[0].GetNumTriangles() : 0, Pl.D / 100.0f);
			++Got;
		}
	}
	Cs.Note += FString::Printf(TEXT("%d %s* meshes, %d pole columns, %d used; "), NComps, *Family, Poles.Num(), Got);
	return Got > 0;
}

bool UBRDestructionTestSubsystem::BenchPostAim(int32 Ci, bool bEndPost)
{
	// aim 40: a post / leg at 30-40 cm above the base. bEndPost: the post at one end of the long axis (notice board, sign);
	// else the central post (post_stand). Muzzle horizontal, from the camera side, ~6 m.
	FBenchCase& Cs = BenchCases[Ci];
	FTarget& T = Targets[Cs.Target];
	const FBox B = T.Box;
	if (!B.IsValid)
	{
		return false;
	}
	const FVector E = B.GetExtent();
	const float Z = static_cast<float>(B.Min.Z + FMath::Clamp(E.Z * 2.0 * 0.3, 20.0, 45.0));
	const FVector Long = E.X >= E.Y ? FVector::ForwardVector : FVector::RightVector;
	FVector Perp = FVector::CrossProduct(FVector::UpVector, Long);
	if (FVector::DotProduct(Perp, T.CamPos - B.GetCenter()) < 0.0)
	{
		Perp = -Perp;
	}
	TArray<float> Ss;
	if (bEndPost)
	{
		for (float S = 0.49f; S >= 0.0f; S -= 0.02f)
		{
			Ss.Add(S);
			Ss.Add(-S);
		}
	}
	else
	{
		for (float S = 0.0f; S <= 0.3f; S += 0.02f)
		{
			Ss.Add(S);
			if (S > 0.0f)
			{
				Ss.Add(-S);
			}
		}
	}
	const float Half = static_cast<float>(FMath::Max(E.X, E.Y));
	for (float S : Ss)
	{
		FVector G = B.GetCenter() + Long * (S * 2.0f * Half);
		G.Z = Z;
		for (float Yaw : {0.0f, 25.0f, -25.0f})
		{
			const FVector D = FRotator(0.0f, (-Perp).Rotation().Yaw + Yaw, 0.0f).Vector();
			const FVector M = G - D * 600.0;
			FHitResult H;
			if (TraceTo(M, G + D * (E.GetMax() + 20.0), H) && BenchIsCaseTarget(Ci, H) && FMath::Abs(H.ImpactPoint.Z - Z) < 5.0)
			{
				Cs.Aims.SetNum(48);
				Cs.Aims[40].P = H.ImpactPoint;
				Cs.Aims[40].M = M;
				Cs.Aims[40].bOk = true;
				// 41-45: across the member's section at the same height (the same hole would let later rounds pass
				// through untouched): lateral offsets along the horizontal perpendicular of the shot
				const FVector Lat = FVector::CrossProduct(FVector::UpVector, D).GetSafeNormal();
				const float Offs[] = {-2.5f, 2.5f, -1.2f, 1.2f, 0.0f};
				for (int32 K = 0; K < 5; ++K)
				{
					FHitResult H2;
					const FVector G2 = H.ImpactPoint + Lat * Offs[K] + FVector(0, 0, (K % 2) ? 1.5 : -1.5);
					FBenchAim& A2 = Cs.Aims[41 + K];
					A2.M = M + Lat * Offs[K];
					A2.bOk = TraceTo(A2.M, G2 + D * 30.0, H2) && BenchIsCaseTarget(Ci, H2);
					A2.P = A2.bOk ? FVector(H2.ImpactPoint) : G2;
				}
				UE_LOG(LogBRBench, Display, TEXT("BRBENCH post aim %s at %s (s %.2f)"), *Cs.Name, *H.ImpactPoint.ToString(), S);
				return true;
			}
		}
	}
	Cs.Note += TEXT("no post found; ");
	return false;
}

// ─── case programmes ────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::BenchCaseSteps(int32 Ci, const TArray<FBenchShotSpec>& Specs, float SettleS)
{
	// baseline frames, the shots, the end still
	BenchGen(SettleS, [this, Ci](TArray<FBenchCmd>& Out)
	{
		const FBenchCase& Cs = BenchCases[Ci];
		if (Cs.Views.Num() > 0)
		{
			FBenchCmd C;
			C.Op = TEXT("camera");
			C.A = Cs.Views[0].GetLocation();
			C.R = Cs.Views[0].Rotator();
			C.F = Cs.ViewFov.IsValidIndex(0) ? Cs.ViewFov[0] : 55.0f;
			Out.Add(C);
		}
		FBenchCmd S;
		S.Op = TEXT("still");
		S.S1 = TEXT("0before");
		Out.Add(S);
	}, TEXT("camera"));
	BenchGen(0.7f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("measure"); Out.Add(C); }, TEXT("measure"));
	int32 CurView = 0;
	for (const FBenchShotSpec& Sp : Specs)
	{
		if (Sp.bRespawn)
		{
			BenchGen(0.3f, [this, Ci](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				FBenchCmd D;
				D.Op = TEXT("despawn");
				Out.Add(D);
				if (!Cs.SpawnId.IsNone())
				{
					FBenchCmd C;
					C.Op = TEXT("spawn");
					C.S1 = Cs.SpawnId.ToString();
					C.S2 = Cs.Overrides;
					C.A = BenchSpot;
					C.R = FRotator(0.0f, (BenchEye - BenchSpot).Rotation().Yaw + 20.0f, 0.0f);
					C.F = 1.0f;
					Out.Add(C);
				}
			}, TEXT("respawn"));
			BenchGen(0.0f, [](TArray<FBenchCmd>&) {}, TEXT("respawned"));
		}
		if (Sp.View >= 0 && Sp.View != CurView)
		{
			CurView = Sp.View;
			const int32 Vi = Sp.View;
			BenchGen(0.3f, [this, Ci, Vi](TArray<FBenchCmd>& Out)
			{
				const FBenchCase& Cs = BenchCases[Ci];
				if (Cs.Views.IsValidIndex(Vi))
				{
					FBenchCmd C;
					C.Op = TEXT("camera");
					C.A = Cs.Views[Vi].GetLocation();
					C.R = Cs.Views[Vi].Rotator();
					C.F = Cs.ViewFov.IsValidIndex(Vi) ? Cs.ViewFov[Vi] : 55.0f;
					Out.Add(C);
				}
			}, TEXT("view"));
		}
		const FBenchShotSpec S = Sp;
		BenchGen(Sp.Wait, [this, Ci, S](TArray<FBenchCmd>& Out)
		{
			const FBenchCase& Cs = BenchCases[Ci];
			if (!Cs.bResolved || !Cs.Aims.IsValidIndex(S.Aim) || !Cs.Aims[S.Aim].bOk)
			{
				return;
			}
			FBenchCmd C;
			C.Op = TEXT("fire");
			C.S1 = S.Gun;
			C.S2 = FString::Printf(TEXT("%s_%s_a%d"), *S.Group, *S.Gun, S.Aim);
			C.S3 = S.Group;
			C.A = Cs.Aims[S.Aim].M;
			C.B = Cs.Aims[S.Aim].P;
			Out.Add(C);
		}, TEXT("fire"));
		if (Sp.Group == TEXT("single") || Sp.Group == TEXT("stress"))
		{
			// review close-ups (executed only with -BRBenchStills=2; the steps exist in every run so the timing is identical)
			for (int32 Side = 0; Side < 2; ++Side)
			{
				BenchGen(Side == 0 ? 0.45f : 0.1f, [this, Ci, S, Side](TArray<FBenchCmd>& Out)
				{
					const FBenchCase& Cs = BenchCases[Ci];
					if (!Cs.bResolved || !Cs.Aims.IsValidIndex(S.Aim) || !Cs.Aims[S.Aim].bOk)
					{
						return;
					}
					const FVector P = Cs.Aims[S.Aim].P;
					const FVector D = (P - Cs.Aims[S.Aim].M).GetSafeNormal();
					const FVector Cp = Side == 0 ? P - D * 75.0 + FVector(0, 0, 6.0) : P + D * 95.0 + FVector(0, 0, 6.0);
					FBenchCmd C;
					C.Op = TEXT("ccam");
					C.S1 = Side == 0 ? TEXT("entry") : TEXT("exit");
					C.A = Cp;
					C.R = (P - Cp).Rotation();
					C.F = 40.0f;
					Out.Add(C);
					FBenchCmd St;
					St.Op = TEXT("still");
					St.S1 = FString::Printf(TEXT("c_%s_%s_%s"), *S.Group, *S.Gun, Side == 0 ? TEXT("entry") : TEXT("exit"));
					St.S2 = TEXT("closeup");
					Out.Add(St);
				}, TEXT("closeup"));
			}
			BenchGen(0.05f, [this, Ci, CurView](TArray<FBenchCmd>& Out)
			{
				const FBenchCase& Cs = BenchCases[Ci];
				const int32 Vi = FMath::Max(0, CurView);
				if (Cs.Views.IsValidIndex(Vi))
				{
					FBenchCmd C;
					C.Op = TEXT("ccam");
					C.S1 = TEXT("view");
					C.A = Cs.Views[Vi].GetLocation();
					C.R = Cs.Views[Vi].Rotator();
					C.F = Cs.ViewFov.IsValidIndex(Vi) ? Cs.ViewFov[Vi] : 55.0f;
					Out.Add(C);
				}
			}, TEXT("closeup back"));
		}
	}
	BenchGen(1.2f, [](TArray<FBenchCmd>& Out)
	{
		FBenchCmd E;
		E.Op = TEXT("end");
		Out.Add(E);
		FBenchCmd S;
		S.Op = TEXT("still");
		S.S1 = TEXT("9after");
		Out.Add(S);
	}, TEXT("end"));
}

void UBRDestructionTestSubsystem::PlanBench()
{
	UWorld* W = GetWorld();
	bBench = true;
	FParse::Value(FCommandLine::Get(), TEXT("BRBenchSeed="), BenchSeed);
	FParse::Value(FCommandLine::Get(), TEXT("BRBenchFps="), BenchFps);
	int32 StillsArg = 1;
	FParse::Value(FCommandLine::Get(), TEXT("BRBenchStills="), StillsArg);
	bBenchStills = StillsArg != 0;
	bBenchCloseups = StillsArg >= 2;   // 2: + entry / exit close-ups after every single shot (review runs)
	FString Only;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRBenchOnly="), Only, false))
	{
		Only.ToLower().ParseIntoArray(BenchOnly, TEXT(","));
	}
	// wave 3: case sets (w2 = the wave-2 cases; rec / sus / ter / cov / soak; w3 = all wave-3 sets but the soak; all)
	FString SetArg = TEXT("w2");
	FParse::Value(FCommandLine::Get(), TEXT("BRBenchSet="), SetArg, false);
	TArray<FString> SetList;
	SetArg.ToLower().ParseIntoArray(SetList, TEXT(","));
	BenchSets = TSet<FString>(SetList);
	FParse::Value(FCommandLine::Get(), TEXT("BRBenchSoakS="), BenchSoakS);
	FParse::Value(FCommandLine::Get(), TEXT("BRPerfForce="), BenchRunLevel);
	const bool bW2 = BenchSets.Contains(TEXT("w2")) || BenchSets.Contains(TEXT("all"));
	const bool bCov = BenchSets.Contains(TEXT("cov")) || BenchSets.Contains(TEXT("w3")) || BenchSets.Contains(TEXT("all"));
	const bool bW3 = BenchSets.Num() > 0 && !(BenchSets.Num() == 1 && BenchSets.Contains(TEXT("w2")));
	TimeoutS = FMath::Max(TimeoutS, 3000.0f + ((BenchSets.Contains(TEXT("soak")) || BenchSets.Contains(TEXT("all"))) ? BenchSoakS + 600.0f : 0.0f));
	// determinism: no dispersion (harness), no wind / gusts, fixed random seeds, a fixed frame cap
	if (UBRShotSubsystem* Sh = W->GetSubsystem<UBRShotSubsystem>())
	{
		Sh->bDispersion = false;
		Sh->WindSpeedMs = 0.0f;
		Sh->Gust = 0.0f;
	}
	FMath::RandInit(BenchSeed);
	FMath::SRandInit(BenchSeed);
	if (APlayerController* Pc = W->GetFirstPlayerController())
	{
		Pc->ConsoleCommand(FString::Printf(TEXT("t.MaxFPS %d"), BenchFps));
	}
	BenchEndFrameHandle = FCoreDelegates::OnEndFrame.AddUObject(this, &UBRDestructionTestSubsystem::OnBenchEndFrame);
	// game-thread cost per frame = wall time of OUR world's tick (bullets, destruction, deferred applies, physics sync / waits,
	// end-of-frame render-state updates). GGameThreadTime is recorded too but goes stale when the viewport skips a Draw.
	BenchTickStartHandle = FWorldDelegates::OnWorldTickStart.AddWeakLambda(this, [this](UWorld* Wd, ELevelTick, float)
	{
		if (Wd == GetWorld())
		{
			BenchTickT0 = FPlatformTime::Seconds();
		}
	});
	BenchTickEndHandle = FWorldDelegates::OnWorldTickEnd.AddWeakLambda(this, [this](UWorld* Wd, ELevelTick, float)
	{
		if (Wd == GetWorld() && BenchTickT0 > 0.0)
		{
			BenchTickAcc += (FPlatformTime::Seconds() - BenchTickT0) * 1000.0;
			BenchTickT0 = 0.0;
		}
	});
	auto WantAny = [this](const FString& Name)
	{
		if (BenchOnly.Num() == 0)
		{
			return true;
		}
		for (const FString& O : BenchOnly)
		{
			if (Name.ToLower().Contains(O))
			{
				return true;
			}
		}
		return false;
	};
	FString Replay;
	if (FParse::Value(FCommandLine::Get(), TEXT("BRBenchReplay="), Replay))
	{
		PlanBenchReplay(Replay);
		if (bW3)
		{
			// the replayed wave-2 list, then the generated wave-3 sets (their programmes re-resolve pieces at run time)
			if (BenchSpot.IsZero() && !FindSpawnSpot(BenchSpot))
			{
				BenchSpot = BenchEye + FVector(1100.0, 500.0, -170.0);
			}
			PlanBenchW3(BenchSets, WantAny);
			BenchGen(0.3f, [](TArray<FBenchCmd>& Out) { FBenchCmd R; R.Op = TEXT("reset"); Out.Add(R); }, TEXT("final reset"));
		}
		return;
	}
	BenchSource = TEXT("generated");
	if (!FindSpawnSpot(BenchSpot))
	{
		BenchSpot = BenchEye + FVector(1100.0, 500.0, -170.0);
		Notes.Add(TEXT("bench: no clear spawn spot found, using a default"));
	}
	UE_LOG(LogBRBench, Display, TEXT("BRBENCH begin (generate) seed %d fps %d spot %s sets %s"), BenchSeed, BenchFps, *BenchSpot.ToString(), *SetArg);

	auto Want = [bW2, WantAny](const FString& Name) { return bW2 && WantAny(Name); };
	// shot programmes
	auto Guns4 = [](TArray<FBenchShotSpec>& S, bool bRespawn = false)
	{
		for (int32 K = 0; K < 4; ++K)
		{
			FBenchShotSpec X;
			X.Gun = GGuns4[K];
			X.Aim = K;
			X.Wait = K == 0 ? 0.6f : 0.8f;
			X.Group = TEXT("single");
			X.bRespawn = bRespawn;
			S.Add(X);
		}
	};
	auto Burst = [](TArray<FBenchShotSpec>& S, int32 N = 10, int32 Aim = 4, const TCHAR* Gun = TEXT("ar15"))
	{
		for (int32 B = 0; B < N; ++B)
		{
			FBenchShotSpec X;
			X.Gun = Gun;
			X.Aim = Aim;
			X.Wait = B == 0 ? 0.9f : 0.1f;   // 600 rounds / min
			X.Group = TEXT("burst");
			S.Add(X);
		}
	};
	auto DTap = [](TArray<FBenchShotSpec>& S, int32 Aim = 5, bool bRespawn = false)
	{
		FBenchShotSpec X;
		X.Gun = TEXT("m700");
		X.Aim = Aim;
		X.Wait = 0.9f;
		X.Group = TEXT("dtap");
		X.bRespawn = bRespawn;
		S.Add(X);
		X.Wait = 0.0f;   // the very next frame: through the hole that was just cut (pending-carve test)
		X.bRespawn = false;
		S.Add(X);
	};
	auto Sustain = [](TArray<FBenchShotSpec>& S, int32 N, const TCHAR* Gun, float Interval)
	{
		for (int32 I = 0; I < N; ++I)
		{
			FBenchShotSpec X;
			X.Gun = Gun;
			X.Aim = 6 + I;
			X.Wait = I == 0 ? 0.9f : Interval;
			X.Group = TEXT("sustain");
			S.Add(X);
		}
	};
	auto Stress = [](TArray<FBenchShotSpec>& S, int32 N, const TCHAR* Gun, int32 First = 40)
	{
		for (int32 I = 0; I < N; ++I)
		{
			FBenchShotSpec X;
			X.Gun = Gun;
			X.Aim = FMath::Min(First + I, 45);
			X.Wait = I == 0 ? 0.9f : 1.0f;
			X.Group = TEXT("stress");
			S.Add(X);
		}
	};

	// a spawned case: reset, spawn at the bench spot (yaw to the bench + 20 deg), resolve view + aims, programme
	auto SpawnCase = [&](const FString& Name, const TCHAR* Id, const FString& Overrides, const TArray<FBenchShotSpec>& Prog, int32 GridN = 0, float GridStep = 6.0f,
	                     bool bPost = false)
	{
		if (!Want(Name))
		{
			return;
		}
		const int32 Ci = BenchNewCase(Name, TEXT("spawn"));
		BenchCases[Ci].SpawnId = FName(Id);
		BenchCases[Ci].Overrides = Overrides;
		BenchGen(0.3f, [Name](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = Name;
			C.S2 = TEXT("spawn");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, Name);
		BenchGen(0.6f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			const FBenchCase& Cs = BenchCases[Ci];
			FBenchCmd C;
			C.Op = TEXT("spawn");
			C.S1 = Cs.SpawnId.ToString();
			C.S2 = Cs.Overrides;
			C.A = BenchSpot;
			C.R = FRotator(0.0f, (BenchEye - BenchSpot).Rotation().Yaw + 20.0f, 0.0f);
			C.F = 1.0f;
			Out.Add(C);
		}, Name + TEXT(" spawn"));
		BenchGen(0.8f, [this, Ci, GridN, GridStep, bPost](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			Cs.bResolved = BenchResolveSpawned(Ci);
			if (Cs.bResolved)
			{
				BenchAddAims(Ci, GridN, GridStep);
				if (bPost)
				{
					BenchPostAim(Ci, false);
				}
			}
		}, Name + TEXT(" resolve"));
		BenchCaseSteps(Ci, Prog, 0.1f);
	};
	auto LevelCase = [&](const FString& Name, const TArray<FString>& Keys, const TArray<FBenchShotSpec>& Prog, int32 GridN = 0, bool bEndPost = false, float MaxDist = 80.0f)
	{
		if (!Want(Name))
		{
			return;
		}
		const int32 Ci = BenchNewCase(Name, TEXT("level"));
		BenchGen(0.3f, [Name](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = Name;
			C.S2 = TEXT("level");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, Name);
		BenchGen(0.8f, [this, Ci, Keys, GridN, bEndPost, MaxDist](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			Cs.bResolved = BenchResolveLevel(Ci, Keys, MaxDist);
			if (Cs.bResolved)
			{
				BenchAddAims(Ci, GridN, 7.0f);
				if (bEndPost)
				{
					BenchPostAim(Ci, true);
				}
				FBenchCmd C;
				C.Op = TEXT("target");
				C.S1 = FString::Join(Cs.Keys, TEXT(","));
				C.A = Cs.Box.Min;
				C.B = Cs.Box.Max;
				Out.Add(C);
			}
		}, Name + TEXT(" resolve"));
		BenchCaseSteps(Ci, Prog, 0.1f);
	};
	auto Ov = [](const TCHAR* Json) { return FString(Json); };

	// ── spawned shapes: every archetype, static (deterministic: a hit does not knock them out of the line)
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_ar500_plate"), TEXT("ar500_plate"), FString(), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		Sustain(P, 30, TEXT("ar15"), 0.2f);
		SpawnCase(TEXT("sp_sheet_panel"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[0.2,100,100]},\"material\":\"sheet_steel\",\"physics\":{\"mode\":\"static\"}}")), P, 30, 6.0f);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		SpawnCase(TEXT("sp_steel_drum"), TEXT("steel_drum"), Ov(TEXT("{\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		SpawnCase(TEXT("sp_pine_plank"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[3.8,30,120]},\"material\":\"pine\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_pine_crate"), TEXT("box"), Ov(TEXT("{\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		SpawnCase(TEXT("sp_plywood"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[1.8,80,80]},\"material\":\"plywood\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P, true);
		SpawnCase(TEXT("sp_brick"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[10.2,21.5,6.5]},\"material\":\"brick\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Stress(P, 4, TEXT("m82"));
		Stress(P, 2, TEXT("m700"), 44);
		SpawnCase(TEXT("stress_post_stand"), TEXT("melon_table"), FString(), P, 0, 6.0f, true);
	}
	{
		TArray<FBenchShotSpec> P;
		Burst(P);
		Guns4(P, true);
		SpawnCase(TEXT("sp_cinder_block"), TEXT("cinder_block"), Ov(TEXT("{\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		SpawnCase(TEXT("sp_concrete_barrier"), TEXT("concrete_barrier"), FString(), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_stone"), TEXT("sphere"), Ov(TEXT("{\"shape\":{\"type\":\"sphere\",\"radiusCm\":35},\"material\":\"stone\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P, true);
		DTap(P, 5, true);
		SpawnCase(TEXT("sp_glass_pane"), TEXT("glass_pane"), FString(), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P, true);
		SpawnCase(TEXT("sp_glass_bottle"), TEXT("glass_bottle"), Ov(TEXT("{\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P, true);
		SpawnCase(TEXT("sp_ceramic_tile"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[1.0,30,30]},\"material\":\"ceramic\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_hdpe_can"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[16,30,40]},\"material\":\"hdpe\",\"hollow\":{\"wallCm\":0.3},\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_rubber_tyre"), TEXT("cylinder"), Ov(TEXT("{\"shape\":{\"type\":\"cylinder\",\"radiusCm\":30,\"heightCm\":20},\"material\":\"rubber\",\"hollow\":{\"wallCm\":1.2},\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_sandbag"), TEXT("box"), Ov(TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[30,50,15]},\"material\":\"sandbag\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		SpawnCase(TEXT("sp_tree_trunk"), TEXT("cylinder"), Ov(TEXT("{\"shape\":{\"type\":\"cylinder\",\"radiusCm\":15,\"heightCm\":250},\"material\":\"tree_wood\",\"physics\":{\"mode\":\"static\"}}")), P);
	}
	// soil: the ground at the spot (no object)
	if (Want(TEXT("sp_soil")))
	{
		const int32 Ci = BenchNewCase(TEXT("sp_soil"), TEXT("ground"));
		BenchGen(0.3f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = TEXT("sp_soil");
			C.S2 = TEXT("ground");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, TEXT("sp_soil"));
		BenchGen(0.8f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			const FVector Sp = BenchSpot;
			const FVector D2 = (BenchEye - Sp).GetSafeNormal2D();
			const FVector Side = FRotator(0.0f, D2.Rotation().Yaw + 45.0f, 0.0f).Vector();
			const FVector M = Sp + Side * 600.0 + FVector(0, 0, 250.0);
			Cs.Aims.SetNum(48);
			static const FVector2D Off[] = {{0, 0}, {40, 0}, {-40, 0}, {0, 40}, {0, -40}, {40, 40}};
			for (int32 K = 0; K < 6; ++K)
			{
				const FVector G = Sp + FVector(Off[K].X, Off[K].Y, 0.0);
				FHitResult H;
				Cs.Aims[K].bOk = TraceTo(G + FVector(0, 0, 200.0), G - FVector(0, 0, 300.0), H);
				Cs.Aims[K].P = Cs.Aims[K].bOk ? FVector(H.ImpactPoint) : G;
				Cs.Aims[K].M = M;
			}
			const FVector CamP = Sp + D2 * 350.0 + FVector(0, 0, 160.0);
			Cs.Views = {FTransform((Sp - CamP).Rotation(), CamP)};
			Cs.ViewFov = {55.0f};
			Cs.Box = FBox(Sp - FVector(100, 100, 50), Sp + FVector(100, 100, 50));
			Cs.Keys = {TEXT("Landscape")};
			Cs.bResolved = true;
			FBenchCmd C;
			C.Op = TEXT("target");
			C.S1 = TEXT("Landscape");
			C.A = Cs.Box.Min;
			C.B = Cs.Box.Max;
			Out.Add(C);
		}, TEXT("sp_soil resolve"));
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P, 5);
		BenchCaseSteps(Ci, P, 0.1f);
	}

	// ── real level objects (real meshes, conversions, Nanite fallbacks, HISM instances)
	if (Want(TEXT("lv_flagpoles")))
	{
		const int32 Ci = BenchNewCase(TEXT("lv_flagpoles"), TEXT("level"));
		BenchGen(0.3f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = TEXT("lv_flagpoles");
			C.S2 = TEXT("level");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, TEXT("lv_flagpoles"));
		BenchGen(0.8f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			Cs.bResolved = BenchResolvePoles(Ci, TEXT("P_WindFlags_000"), 3);
			if (Cs.bResolved)
			{
				FBenchCmd C;
				C.Op = TEXT("target");
				C.S1 = FString::Join(Cs.Keys, TEXT(","));
				C.A = Cs.Box.Min;
				C.B = Cs.Box.Max;
				Out.Add(C);
			}
		}, TEXT("lv_flagpoles resolve"));
		// pole 0: 5.56 then .50 (first hit = conversion of the merged mesh); pole 1: .308, 9 mm; pole 2: 5-round 5.56 burst
		TArray<FBenchShotSpec> P;
		auto Add = [&P](const TCHAR* Gun, int32 Aim, int32 View, float Wait, const TCHAR* Group)
		{
			FBenchShotSpec X;
			X.Gun = Gun;
			X.Aim = Aim;
			X.View = View;
			X.Wait = Wait;
			X.Group = Group;
			P.Add(X);
		};
		Add(TEXT("ar15"), 0, 0, 0.6f, TEXT("single"));
		Add(TEXT("m82"), 1, 0, 0.9f, TEXT("single"));
		Add(TEXT("m700"), 2, 1, 0.9f, TEXT("single"));
		Add(TEXT("p17"), 3, 1, 0.9f, TEXT("single"));
		for (int32 B = 0; B < 5; ++B)
		{
			Add(TEXT("ar15"), 4, 2, B == 0 ? 0.9f : 0.1f, TEXT("burst"));
		}
		BenchCaseSteps(Ci, P, 0.1f);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		DTap(P);
		Stress(P, 3, TEXT("m82"));
		LevelCase(TEXT("lv_notice_board"), {TEXT("notice_board")}, P, 0, true);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		LevelCase(TEXT("lv_pallet"), {TEXT("pallet")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		Sustain(P, 20, TEXT("p17"), 0.25f);
		LevelCase(TEXT("lv_shed_wall"), {TEXT("shed_wall")}, P, 20);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		LevelCase(TEXT("lv_jersey_barrier"), {TEXT("barrier_jersey")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		LevelCase(TEXT("lv_road_barrier"), {TEXT("concrete_road_barrier")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		LevelCase(TEXT("lv_rock"), {TEXT("namaqualand_rocks_02_a")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		LevelCase(TEXT("lv_ammo_can"), {TEXT("ammo_can")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		LevelCase(TEXT("lv_sandbag"), {TEXT("sandbag_front")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		Burst(P);
		LevelCase(TEXT("lv_military_crate"), {TEXT("military_crate"), TEXT("wooden_crate")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		LevelCase(TEXT("lv_tyre"), {TEXT("old_tyre")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		FBenchShotSpec X;
		X.Gun = TEXT("m700");
		X.Aim = 0;
		X.Wait = 0.6f;
		X.Group = TEXT("single");
		P.Add(X);
		LevelCase(TEXT("lv_fluorescent"), {TEXT("fluorescent")}, P);
	}
	{
		TArray<FBenchShotSpec> P;
		Guns4(P);
		LevelCase(TEXT("lv_steel_stand"), {TEXT("W3_Stand_steel")}, P, 0, false, 120.0f);
	}

	// ── blasts: 1 kg TNT among spawned objects, and next to the shed (real level geometry)
	if (Want(TEXT("blast_cluster")))
	{
		const int32 Ci = BenchNewCase(TEXT("blast_cluster"), TEXT("blast"));
		BenchGen(0.3f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = TEXT("blast_cluster");
			C.S2 = TEXT("blast");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, TEXT("blast_cluster"));
		BenchGen(0.6f, [this](TArray<FBenchCmd>& Out)
		{
			struct FObj { const TCHAR* Id; const TCHAR* Ov; FVector Off; };
			const FObj Objs[] = {
				{TEXT("box"), TEXT(""), FVector(160, 0, 0)},
				{TEXT("cinder_block"), TEXT(""), FVector(-160, 0, 0)},
				{TEXT("glass_pane"), TEXT(""), FVector(0, 180, 0)},
				{TEXT("steel_drum"), TEXT(""), FVector(0, -170, 0)},
				{TEXT("box"), TEXT("{\"shape\":{\"type\":\"box\",\"sizeCm\":[3.8,30,120]},\"material\":\"pine\",\"physics\":{\"mode\":\"static\"}}"), FVector(130, 130, 0)},
				{TEXT("concrete_barrier"), TEXT(""), FVector(-120, -250, 0)},
				{TEXT("glass_bottle"), TEXT(""), FVector(-110, 120, 0)}};
			const float Yaw = (BenchEye - BenchSpot).Rotation().Yaw;
			for (const FObj& O : Objs)
			{
				FBenchCmd C;
				C.Op = TEXT("spawn");
				C.S1 = O.Id;
				C.S2 = O.Ov;
				C.A = BenchSpot + FRotator(0.0f, Yaw, 0.0f).RotateVector(O.Off);
				C.R = FRotator(0.0f, Yaw + 20.0f, 0.0f);
				C.F = 1.0f;
				Out.Add(C);
			}
		}, TEXT("blast_cluster spawn"));
		BenchGen(1.2f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			FBenchCase& Cs = BenchCases[Ci];
			// 12-15 m off, 2.5 m up, with a clear line of sight to the charge (not from under the bench shed roof)
			const FVector D2 = (BenchEye - BenchSpot).GetSafeNormal2D();
			FVector CamP = BenchSpot + FVector(0, 1200.0, 250.0);
			for (const float Yaw : {90.0f, -90.0f, 60.0f, -60.0f, 120.0f, -120.0f, 0.0f})
			{
				const FVector P = BenchSpot + FRotator(0.0f, D2.Rotation().Yaw + Yaw, 0.0f).Vector() * 1300.0 + FVector(0, 0, 250.0);
				FHitResult H;
				if (!TraceTo(P, BenchSpot + FVector(0, 0, 60.0), H) || H.Distance > 1000.0)
				{
					FHitResult Up;
					if (!TraceTo(P, P + FVector(0, 0, 3000.0), Up))
					{
						CamP = P;
						break;
					}
				}
			}
			FBenchCmd C;
			C.Op = TEXT("camera");
			C.A = CamP;
			C.R = (BenchSpot + FVector(0, 0, 60.0) - CamP).Rotation();
			C.F = 60.0f;
			Out.Add(C);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("0before");
			Out.Add(S);
			Cs.bResolved = true;
		}, TEXT("blast_cluster camera"));
		BenchGen(0.8f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("measure"); Out.Add(C); }, TEXT("measure"));
		BenchGen(0.7f, [this](TArray<FBenchCmd>& Out)
		{
			FHitResult G;
			FVector P = BenchSpot;
			if (TraceTo(P + FVector(0, 0, 100.0), P - FVector(0, 0, 500.0), G))
			{
				P = G.ImpactPoint + FVector(0, 0, 10.0);
			}
			FBenchCmd C;
			C.Op = TEXT("blast");
			C.A = P;
			C.F = 1.0f;
			Out.Add(C);
		}, TEXT("blast"));
		BenchGen(0.25f, [](TArray<FBenchCmd>& Out) { FBenchCmd S; S.Op = TEXT("still"); S.S1 = TEXT("1t025"); Out.Add(S); }, TEXT("still"));
		BenchGen(3.0f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd E;
			E.Op = TEXT("end");
			Out.Add(E);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("9after");
			Out.Add(S);
		}, TEXT("end"));
	}
	if (Want(TEXT("blast_shed")))
	{
		const int32 Ci = BenchNewCase(TEXT("blast_shed"), TEXT("blast"));
		BenchGen(0.3f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd C;
			C.Op = TEXT("case");
			C.S1 = TEXT("blast_shed");
			C.S2 = TEXT("blast");
			Out.Add(C);
			FBenchCmd R;
			R.Op = TEXT("reset");
			Out.Add(R);
		}, TEXT("blast_shed"));
		BenchGen(0.8f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			// the shed: union of the components of actors named shed_0*; the charge on the ground 2 m outside its
			// bench-side face; camera 18 m off, 3 m up
			FBenchCase& Cs = BenchCases[Ci];
			FBox B(ForceInit);
			for (TActorIterator<AActor> It(GetWorld()); It; ++It)
			{
				if (It->GetName().StartsWith(TEXT("shed_0")) || It->GetActorNameOrLabel().StartsWith(TEXT("shed_0")))
				{
					FVector O, E;
					It->GetActorBounds(true, O, E, false);
					if (E.GetMax() < 2000.0)
					{
						B += FBox(O - E, O + E);
					}
				}
			}
			if (!B.IsValid)
			{
				Cs.Note += TEXT("no shed_0* actors; ");
				return;
			}
			const FVector C0 = B.GetCenter();
			FVector D2 = (BenchEye - C0).GetSafeNormal2D();
			// the face of the box toward the bench along D2
			const FVector E = B.GetExtent();
			const double Tx = FMath::Abs(D2.X) > 1e-3 ? E.X / FMath::Abs(D2.X) : 1e9;
			const double Ty = FMath::Abs(D2.Y) > 1e-3 ? E.Y / FMath::Abs(D2.Y) : 1e9;
			FVector P = C0 + D2 * (FMath::Min(Tx, Ty) + 200.0);
			FHitResult G;
			if (TraceTo(FVector(P.X, P.Y, B.Min.Z + 150.0), FVector(P.X, P.Y, B.Min.Z - 800.0), G))
			{
				P = G.ImpactPoint + FVector(0, 0, 10.0);
			}
			Cs.Box = B;
			Cs.Keys = {TEXT("shed")};
			Cs.Aims.SetNum(48);
			Cs.Aims[0].P = P;
			Cs.Aims[0].bOk = true;
			const FVector CamP = P + FRotator(0.0f, D2.Rotation().Yaw + 35.0f, 0.0f).Vector() * 1800.0 + FVector(0, 0, 300.0);
			Cs.Views = {FTransform((C0 - CamP).Rotation(), CamP)};
			Cs.ViewFov = {65.0f};
			Cs.bResolved = true;
			FBenchCmd C;
			C.Op = TEXT("target");
			C.S1 = TEXT("shed");
			C.A = B.Min;
			C.B = B.Max;
			Out.Add(C);
			FBenchCmd Cam;
			Cam.Op = TEXT("camera");
			Cam.A = CamP;
			Cam.R = (C0 - CamP).Rotation();
			Cam.F = 65.0f;
			Out.Add(Cam);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("0before");
			Out.Add(S);
		}, TEXT("blast_shed resolve"));
		BenchGen(0.8f, [](TArray<FBenchCmd>& Out) { FBenchCmd C; C.Op = TEXT("measure"); Out.Add(C); }, TEXT("measure"));
		BenchGen(0.7f, [this, Ci](TArray<FBenchCmd>& Out)
		{
			const FBenchCase& Cs = BenchCases[Ci];
			if (!Cs.bResolved)
			{
				return;
			}
			FBenchCmd C;
			C.Op = TEXT("blast");
			C.A = Cs.Aims[0].P;
			C.F = 1.0f;
			Out.Add(C);
		}, TEXT("blast"));
		BenchGen(0.25f, [](TArray<FBenchCmd>& Out) { FBenchCmd S; S.Op = TEXT("still"); S.S1 = TEXT("1t025"); Out.Add(S); }, TEXT("still"));
		BenchGen(3.0f, [](TArray<FBenchCmd>& Out)
		{
			FBenchCmd E;
			E.Op = TEXT("end");
			Out.Add(E);
			FBenchCmd S;
			S.Op = TEXT("still");
			S.S1 = TEXT("9after");
			Out.Add(S);
		}, TEXT("end"));
	}
	// ── wave 3 coverage cases (COVERAGE's tree / AR500 / chain-link / shed policies; QA measures) ──
	if (bCov)
	{
		auto WantCov = [WantAny](const FString& Name) { return WantAny(Name); };
		auto CovCase = [&](const FString& Name, const TArray<FString>& Keys, const TArray<FBenchShotSpec>& Prog, int32 GridN, bool bEndPost, float MaxDist)
		{
			if (!WantCov(Name))
			{
				return;
			}
			const int32 Ci = BenchNewCase(Name, TEXT("coverage"));
			BenchGen(0.3f, [Name](TArray<FBenchCmd>& Out)
			{
				FBenchCmd C;
				C.Op = TEXT("case");
				C.S1 = Name;
				C.S2 = TEXT("coverage");
				Out.Add(C);
				FBenchCmd R;
				R.Op = TEXT("reset");
				Out.Add(R);
			}, Name);
			BenchGen(0.8f, [this, Ci, Keys, GridN, bEndPost, MaxDist](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				Cs.bResolved = BenchResolveLevel(Ci, Keys, MaxDist);
				if (Cs.bResolved)
				{
					BenchAddAims(Ci, GridN, 6.0f);
					if (bEndPost || BenchCases[Ci].Name == TEXT("cov_shed"))
					{
						BenchPostAim(Ci, bEndPost);   // shed: the post itself (centre mode)
					}
					FBenchCmd C;
					C.Op = TEXT("target");
					C.S1 = FString::Join(Cs.Keys, TEXT(","));
					C.A = Cs.Box.Min;
					C.B = Cs.Box.Max;
					Out.Add(C);
					// top-down probe over the object (roof / crown height) and a census of pieces before
					FBenchCmd P;
					P.Op = TEXT("probe");
					P.S2 = TEXT("top_before");
					P.A = FVector(Cs.Box.GetCenter().X, Cs.Box.GetCenter().Y, Cs.Box.Max.Z + 300.0);
					P.B = FVector(Cs.Box.GetCenter().X, Cs.Box.GetCenter().Y, Cs.Box.Min.Z - 50.0);
					Out.Add(P);
					FBenchCmd K;
					K.Op = TEXT("census");
					K.S1 = TEXT("before");
					Out.Add(K);
				}
			}, Name + TEXT(" resolve"));
			BenchCaseSteps(Ci, Prog, 0.1f);
			BenchGen(2.5f, [this, Ci](TArray<FBenchCmd>& Out)
			{
				const FBenchCase& Cs = BenchCases[Ci];
				if (!Cs.bResolved)
				{
					return;
				}
				FBenchCmd P;
				P.Op = TEXT("probe");
				P.S2 = TEXT("top_after");
				P.A = FVector(Cs.Box.GetCenter().X, Cs.Box.GetCenter().Y, Cs.Box.Max.Z + 300.0);
				P.B = FVector(Cs.Box.GetCenter().X, Cs.Box.GetCenter().Y, Cs.Box.Min.Z - 50.0);
				Out.Add(P);
				FBenchCmd K;
				K.Op = TEXT("census");
				K.S1 = TEXT("after");
				Out.Add(K);
				FBenchCmd S;
				S.Op = TEXT("still");
				S.S1 = TEXT("9late");
				Out.Add(S);
			}, Name + TEXT(" after"));
		};
		{
			// tree: .50 BMG x9 across the trunk section at chest height (sever), then .308 x4 into the crown height (branches)
			TArray<FBenchShotSpec> P;
			Sustain(P, 9, TEXT("m82"), 0.7f);
			Guns4(P);
			// COVERAGE: Nanite trees (SM_Env2_broad / fir) are FX + bookkeeping by design; the classic-mesh pines are the felling trees
			CovCase(TEXT("cov_tree"), {TEXT("SM_BR_pine_a"), TEXT("SM_BR_pine_b"), TEXT("!stump"), TEXT("!sapling"), TEXT("#h400")}, P, 9, false, 90.0f);
		}
		if (BenchOnly.ContainsByPredicate([](const FString& O) { return O.Equals(TEXT("cov_rock"), ESearchCase::IgnoreCase); }))
		{
			// (only when asked for by name: --only cov_rock - keeps the cov set comparable with F1 / F2)
			// rock (LEAD F3 eyeball, CORE r5 per-instance ISM hides): one .308 into a scatter rock instance -> it is kicked loose as
			// a piece; the stills 0before / 9after / 9late show whether the ISM instance really hides (no doubled rock)
			TArray<FBenchShotSpec> P;
			Sustain(P, 1, TEXT("m700"), 0.7f);
			CovCase(TEXT("cov_rock"), {TEXT("namaqualand_rocks_02"), TEXT("!stones")}, P, 1, false, 40.0f);
		}
		if (BenchOnly.ContainsByPredicate([](const FString& O) { return O.Equals(TEXT("cov_stone"), ESearchCase::IgnoreCase); }))
		{
			// a small scatter stone: one .308 kicks it loose (a simulating piece flies off) - the instance must hide
			TArray<FBenchShotSpec> P;
			Sustain(P, 1, TEXT("m700"), 0.7f);
			CovCase(TEXT("cov_stone"), {TEXT("namaqualand_stones_01")}, P, 1, false, 40.0f);
		}
		if (WantCov(TEXT("cov_plate")))
		{
			// AR500 range plate steel-25 (BRRangeTargets table: centre (2500, -580.84, 135) cm, face normal (-0.9763, 0.2164, 0),
			// 45 x 75 cm, 3/8"): 4 guns + a 10-round 5.56 burst (must never perforate), then .50 x2 (perforates per the penetration
			// model); from 15 m in front of the face, aims spread +-12 cm on the face
			const int32 Ci = BenchNewCase(TEXT("cov_plate"), TEXT("coverage"));
			BenchGen(0.3f, [](TArray<FBenchCmd>& Out)
			{
				FBenchCmd C;
				C.Op = TEXT("case");
				C.S1 = TEXT("cov_plate");
				C.S2 = TEXT("coverage");
				Out.Add(C);
				FBenchCmd R;
				R.Op = TEXT("reset");
				Out.Add(R);
			}, TEXT("cov_plate"));
			BenchGen(0.8f, [this, Ci](TArray<FBenchCmd>& Out)
			{
				FBenchCase& Cs = BenchCases[Ci];
				FTarget& T = Targets[Cs.Target];
				const FVector Ctr(2500.0, -580.84, 135.0);
				const FVector Nrm = FVector(-0.97630, 0.21644, 0.0).GetSafeNormal();
				FHitResult H;
				if (!TraceTo(Ctr + Nrm * 800.0, Ctr - Nrm * 50.0, H) || !H.GetComponent())
				{
					Cs.Note += TEXT("steel-25 plate not found by a trace; ");
					return;
				}
				UPrimitiveComponent* Pc = H.GetComponent();
				T.Comp = Pc;
				T.Actor = Pc->GetOwner();
				T.Box = Pc->Bounds.GetBox();
				T.Name = FString::Printf(TEXT("%s.%s (steel-25)"), Pc->GetOwner() ? *Pc->GetOwner()->GetName() : TEXT("?"), *Pc->GetName());
				Cs.Box = T.Box;
				Cs.Keys = {Pc->GetName(), Pc->GetOwner() ? Pc->GetOwner()->GetName() : FString(), TEXT("steel")};
				if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(Pc))
				{
					Cs.Keys.Add(Sm->GetStaticMesh() ? Sm->GetStaticMesh()->GetName() : FString());
				}
				const FVector R = FVector::CrossProduct(FVector::UpVector, -Nrm).GetSafeNormal();
				const FVector2D Off[] = {{0, 0}, {10, 8}, {-10, -6}, {4, -12}, {-6, 12}, {12, -10}};
				Cs.Aims.SetNum(48);
				for (int32 K = 0; K < 6; ++K)
				{
					const FVector P = Ctr + R * Off[K].X + FVector(0, 0, Off[K].Y);
					Cs.Aims[K].M = P + Nrm * 1500.0 + FVector(0, 0, 20.0);
					FHitResult H2;
					Cs.Aims[K].bOk = TraceTo(Cs.Aims[K].M, P - Nrm * 20.0, H2) && H2.GetComponent() == Pc;
					Cs.Aims[K].P = Cs.Aims[K].bOk ? FVector(H2.ImpactPoint) : P;
				}
				const FVector CamP = Ctr + Nrm * 300.0 + R * 150.0 + FVector(0, 0, 30.0);
				Cs.Views = {FTransform((Ctr - CamP).Rotation(), CamP)};
				Cs.ViewFov = {50.0f};
				Cs.bResolved = Cs.Aims[0].bOk;
				UE_LOG(LogBRBench, Display, TEXT("BRBENCH target cov_plate: %s, aims ok %d"), *T.Name, Cs.Aims[0].bOk ? 1 : 0);
				FBenchCmd C;
				C.Op = TEXT("target");
				C.S1 = FString::Join(Cs.Keys, TEXT(","));
				C.A = Cs.Box.Min;
				C.B = Cs.Box.Max;
				Out.Add(C);
			}, TEXT("cov_plate resolve"));
			// the plate SWINGS when hit (BRRangeTargets): singles 3 s apart so it hangs still again, then the burst (later rounds
			// may miss a swinging plate - real), then .50 BMG after a 4 s pause
			TArray<FBenchShotSpec> P;
			Guns4(P);
			for (FBenchShotSpec& S : P)
			{
				S.Wait = 3.0f;
			}
			Burst(P);
			P[4].Wait = 3.5f;
			FBenchShotSpec X;
			X.Gun = TEXT("m82");
			X.Aim = 5;
			X.Wait = 4.0f;
			X.Group = TEXT("single");
			P.Add(X);
			BenchCaseSteps(Ci, P, 0.1f);
		}
		{
			// chain-link: 16 x 5.56 on a 4 x 4 grid (6 cm) - wire interceptions, cut holes
			TArray<FBenchShotSpec> P;
			Sustain(P, 16, TEXT("ar15"), 0.25f);
			CovCase(TEXT("cov_wire"), {TEXT("modular_chainlink_fence"), TEXT("chainlink"), TEXT("!post"), TEXT("!door"), TEXT("!gate")}, P, 16, false, 120.0f);
		}
		{
			// shed: .50 BMG x6 into an end post at 30 % height (the roof should come down when its posts are cut)
			TArray<FBenchShotSpec> P;
			Stress(P, 4, TEXT("m82"));
			Stress(P, 2, TEXT("m82"), 44);
			CovCase(TEXT("cov_shed"), {TEXT("shed_post")}, P, 0, false, 150.0f);
		}
	}
	// ── wave 3 generated sets (BRDestructionTestW3.cpp) ──
	if (bW3)
	{
		PlanBenchW3(BenchSets, WantAny);
	}
	// leave the range clean for whatever runs next
	BenchGen(0.3f, [](TArray<FBenchCmd>& Out) { FBenchCmd R; R.Op = TEXT("reset"); Out.Add(R); }, TEXT("final reset"));
	UE_LOG(LogBRBench, Display, TEXT("BRBENCH planned %d cases"), BenchCases.Num());
}

void UBRDestructionTestSubsystem::PlanBenchReplay(const FString& File)
{
	FString Text;
	TSharedPtr<FJsonObject> Root;
	if (!FFileHelper::LoadFileToString(Text, *File) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
	{
		UE_LOG(LogBRBench, Error, TEXT("BRBENCH replay: cannot read %s"), *File);
		Notes.Add(FString::Printf(TEXT("bench replay: cannot read %s"), *J(File)));
		return;
	}
	bBenchReplay = true;
	BenchSource = File;
	BenchSpot = ReadVec(Root, TEXT("spot"));
	const TArray<TSharedPtr<FJsonValue>>* Cmds = nullptr;
	if (!Root->TryGetArrayField(TEXT("cmds"), Cmds) || !Cmds)
	{
		return;
	}
	// group chained commands into one step (same frame), honour -BRBenchOnly by case name
	TArray<TArray<FBenchCmd>> Groups;
	TArray<float> Waits;
	bool bSkipCase = false;
	for (const TSharedPtr<FJsonValue>& V : *Cmds)
	{
		const TSharedPtr<FJsonObject> O = V->AsObject();
		if (!O)
		{
			continue;
		}
		FBenchCmd C;
		C.Op = O->GetStringField(TEXT("op"));
		C.Wait = static_cast<float>(O->GetNumberField(TEXT("w")));
		C.bChain = O->HasField(TEXT("chain")) && O->GetBoolField(TEXT("chain"));
		O->TryGetStringField(TEXT("s1"), C.S1);
		O->TryGetStringField(TEXT("s2"), C.S2);
		O->TryGetStringField(TEXT("s3"), C.S3);
		C.A = ReadVec(O, TEXT("a"));
		C.B = ReadVec(O, TEXT("b"));
		const FVector Rv = ReadVec(O, TEXT("r"));
		C.R = FRotator(Rv.X, Rv.Y, Rv.Z);
		O->TryGetNumberField(TEXT("f"), C.F);
		if (C.Op == TEXT("case"))
		{
			bSkipCase = false;
			if (BenchOnly.Num() > 0)
			{
				bSkipCase = true;
				for (const FString& K : BenchOnly)
				{
					bSkipCase &= !C.S1.ToLower().Contains(K);
				}
			}
		}
		if (bSkipCase && C.Op != TEXT("reset"))
		{
			continue;
		}
		if (C.bChain && Groups.Num() > 0)
		{
			Groups.Last().Add(C);
		}
		else
		{
			Groups.Add({C});
			Waits.Add(C.Wait);
		}
	}
	for (int32 G = 0; G < Groups.Num(); ++G)
	{
		const TArray<FBenchCmd> Cs = Groups[G];
		At(Waits[G], [this, Cs]()
		{
			for (const FBenchCmd& C : Cs)
			{
				BenchExec(C);
			}
		}, TEXT("replay"));
	}
	UE_LOG(LogBRBench, Display, TEXT("BRBENCH begin (replay %s): %d commands in %d steps"), *File, Cmds->Num(), Groups.Num());
}

// ─── output ─────────────────────────────────────────────────────────────────────────────────────────────────────────
void UBRDestructionTestSubsystem::BenchWrite(bool bFinal)
{
	// commands (the replay list)
	{
		TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
		Root->SetNumberField(TEXT("version"), 1);
		Root->SetNumberField(TEXT("seed"), BenchSeed);
		Root->SetNumberField(TEXT("fps"), BenchFps);
		Root->SetArrayField(TEXT("spot"), Arr(BenchSpot));
		TArray<TSharedPtr<FJsonValue>> L;
		for (const FBenchCmd& C : BenchCmds)
		{
			TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("op"), C.Op);
			O->SetNumberField(TEXT("w"), C.Wait);
			if (C.bChain)
			{
				O->SetBoolField(TEXT("chain"), true);
			}
			if (!C.S1.IsEmpty()) O->SetStringField(TEXT("s1"), C.S1);
			if (!C.S2.IsEmpty()) O->SetStringField(TEXT("s2"), C.S2);
			if (!C.S3.IsEmpty()) O->SetStringField(TEXT("s3"), C.S3);
			if (!C.A.IsZero()) O->SetArrayField(TEXT("a"), Arr(C.A));
			if (!C.B.IsZero()) O->SetArrayField(TEXT("b"), Arr(C.B));
			if (!C.R.IsZero()) O->SetArrayField(TEXT("r"), Arr(FVector(C.R.Pitch, C.R.Yaw, C.R.Roll)));
			if (C.F != 0.0f) O->SetNumberField(TEXT("f"), C.F);
			L.Add(MakeShared<FJsonValueObject>(O));
		}
		Root->SetArrayField(TEXT("cmds"), L);
		FString S;
		const TSharedRef<TJsonWriter<>> Wr = TJsonWriterFactory<>::Create(&S);
		FJsonSerializer::Serialize(Root, Wr);
		FFileHelper::SaveStringToFile(S, *Out(TEXT("commands.json")));
	}
	// bench.json: cases + shots
	FString Js = TEXT("{\n");
	Js += FString::Printf(TEXT(" \"version\": 1, \"final\": %s, \"mode\": \"%s\", \"source\": \"%s\", \"seed\": %d, \"fps\": %d, \"spot\": %s, \"wall_s\": %.1f,\n"),
	                      bFinal ? TEXT("true") : TEXT("false"), bBenchReplay ? TEXT("replay") : TEXT("generate"), *J(BenchSource), BenchSeed, BenchFps, *JVec(BenchSpot),
	                      FPlatformTime::Seconds() - StartWall);
	Js += TEXT(" \"cases\": [\n");
	for (int32 I = 0; I < BenchCases.Num(); ++I)
	{
		const FBenchCase& C = BenchCases[I];
		Js += FString::Printf(TEXT("  {\"i\": %d, \"name\": \"%s\", \"kind\": \"%s\", \"target\": \"%s\", \"keys\": [%s], \"box\": [%s, %s], \"measure_frame\": %llu, \"end_frame\": %llu, \"blast_frame\": %llu, \"blast_ms\": %.2f, \"blast_kg\": %.2f, \"tris_start\": %d, \"tris_end\": %d, \"note\": \"%s\"}%s\n"),
		                      I, *J(C.Name), *C.Kind, Targets.IsValidIndex(C.Target) ? *J(Targets[C.Target].Name) : TEXT(""),
		                      *FString::JoinBy(C.Keys, TEXT(", "), [](const FString& K) { return FString::Printf(TEXT("\"%s\""), *J(K)); }),
		                      *JVec(C.Box.IsValid ? C.Box.Min : FVector::ZeroVector), *JVec(C.Box.IsValid ? C.Box.Max : FVector::ZeroVector), C.MeasureFrame, C.EndFrame,
		                      C.BlastFrame, C.BlastMs, C.BlastKg, C.TrisStart, C.TrisEnd, *J(C.Note), I + 1 < BenchCases.Num() ? TEXT(",") : TEXT(""));
	}
	Js += TEXT(" ],\n \"shots\": [\n");
	bool bFirst = true;
	for (const FShotLog& S : Shots)
	{
		if (S.Case < 0)
		{
			continue;
		}
		Js += FString::Printf(TEXT("%s  {\"case\": %d, \"group\": \"%s\", \"label\": \"%s\", \"gun\": \"%s\", \"n\": %d, \"from\": %s, \"to\": %s, \"fire_frame\": %llu, \"impact_frame\": %llu, \"geo_frame\": %llu, \"geo_what\": \"%s\", \"fire_t\": %.4f, \"geo_t\": %.4f, \"pre\": \"%s\", \"tris_near\": %d, \"done\": %s, \"result\": \"%s\", \"impact\": %s, \"energy_j\": %.0f, \"speed_ms\": %.0f, \"tof_s\": %.4f}"),
		                      bFirst ? TEXT("") : TEXT(",\n"), S.Case, *S.Group, *J(S.Label), *S.Gun, S.ShotN, *JVec(S.From), *JVec(S.To), S.FireFrame, S.ImpactFrame, S.GeoFrame,
		                      *S.GeoWhat, S.FireT, S.GeoT, *J(S.PreTrace), S.TrisNear, S.bDone ? TEXT("true") : TEXT("false"), *J(S.Result), *JVec(S.Impact), S.EnergyJ,
		                      S.SpeedMs, S.TofS);
		bFirst = false;
	}
	Js += TEXT("\n ],\n");
	Js += BenchW3Json();
	Js += TEXT(" \"notes\": [");
	for (int32 I = 0; I < Notes.Num(); ++I)
	{
		Js += FString::Printf(TEXT("%s\"%s\""), I ? TEXT(", ") : TEXT(""), *J(Notes[I]));
	}
	Js += TEXT("]\n}\n");
	FFileHelper::SaveStringToFile(Js, *Out(TEXT("bench.json")));
	// frames
	FString Csv = TEXT("frame,t,wall_ms,gt_ms,rt_ms,harness_ms,case,flags,wt_ms,gpu_ms,glvl,clvl,budget,pieces,awake,mem_mb\n");
	Csv.Reserve(BenchFrames.Num() * 80);
	for (const FBenchFrame& F : BenchFrames)
	{
		Csv += FString::Printf(TEXT("%llu,%.4f,%.3f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%d,%d,%d,%d,%d,%d\n"), F.F, F.T, F.WallMs, F.GtMs, F.RtMs, F.HarnessMs, F.Case, F.Flags, F.WtMs,
		                       F.GpuMs, F.GLvl, F.CLvl, F.BudgetPct, F.Pieces, F.Awake, F.MemMb);
	}
	FFileHelper::SaveStringToFile(Csv, *Out(TEXT("bench_frames.csv")));
	if (bFinal)
	{
		UE_LOG(LogBRBench, Display, TEXT("BRBENCH done: %d cases, %d frames -> %s"), BenchCases.Num(), BenchFrames.Num(), *OutDir);
	}
}
