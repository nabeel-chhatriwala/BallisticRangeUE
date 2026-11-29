// Procedural mesh generators for the BOOM spawnables (agent BOOM): "watermelon", "bet_jar" (binary exploding target jar /
// pail), "post_stand" (wooden target stand), "boom_board" (splintered post stub). Spec: "shape": {"type": "generator", "name": "<name>", ...params}.
// Numeric params accept a number or a [min, max] range (random per spawn).
#include "Boom/BRBoomMesh.h"
#include "Boom/BRBoomSubsystem.h"
#include "Engine/World.h"
#include "Data/BRBehaviour.h"
#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Materials/MaterialInterface.h"

using namespace BRBoomMesh;

namespace
{
UMaterialInterface* BoomGenLoadMat(const TSharedPtr<FJsonObject>& Shape, const TCHAR* Key, const TCHAR* Default)
{
	const FString P = BRData::Str(Shape, Key, Default);
	UMaterialInterface* M = LoadObject<UMaterialInterface>(nullptr, *P, nullptr, LOAD_NoWarn | LOAD_Quiet);
	return M ? M : LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
}

float Range(const TSharedPtr<FJsonObject>& O, const TCHAR* Key, float Def, FRandomStream& R)
{
	const TSharedPtr<FJsonValue> V = BRData::Get(O, Key);
	if (!V)
	{
		return Def;
	}
	if (V->Type == EJson::Array)
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
		if (A.Num() >= 2)
		{
			return R.FRandRange(static_cast<float>(A[0]->AsNumber()), static_cast<float>(A[1]->AsNumber()));
		}
		return A.Num() == 1 ? static_cast<float>(A[0]->AsNumber()) : Def;
	}
	return V->Type == EJson::Number ? static_cast<float>(V->AsNumber()) : Def;
}

bool GenWatermelon(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)
{
	FRandomStream R(Seed * 7919 + 13);
	FMelonShape S;
	S.Seed = Seed * 31 + 7;
	S.A = Range(Shape, TEXT("lengthCm"), 28.0f, R) * 0.5f;
	S.B = Range(Shape, TEXT("widthCm"), 22.2f, R) * 0.5f;
	S.C = S.B * Range(Shape, TEXT("heightRatio"), 0.98f, R);
	const int32 Nt = FMath::Clamp(static_cast<int32>(BRData::Num(Shape, TEXT("rings"), 48)), 12, 96);
	const int32 Np = FMath::Clamp(static_cast<int32>(BRData::Num(Shape, TEXT("segments"), 64)), 16, 128);
	const FVector3f Ctr(0, 0, MelonCentreZ(S));
	FBuilder B(1);
	MelonBuilder(B, S, TArray<FDent>(), Nt, Np, Ctr);
	B.ToDynamicMesh(Out.Mesh, true);
	// the shared, look-tunable melon material of the BOOM subsystem (boom.json look.melon) unless the spec names one
	UMaterialInterface* Mel = nullptr;
	if (!BRData::Get(Shape, TEXT("material")).IsValid() && World)
	{
		if (UBRBoomSubsystem* Bm = World->GetSubsystem<UBRBoomSubsystem>())
		{
			Bm->EnsureAssets();
			Mel = Bm->GetMelonMaterial();
		}
	}
	Out.Materials.Add(Mel ? Mel : BoomGenLoadMat(Shape, TEXT("material"), TEXT("/Game/BRBoom/Materials/M_BRBoom_Melon.M_BRBoom_Melon")));
	Out.VolumeCm3 = MelonVolumeCm3(S);
	TArray<FVector> H;
	for (int32 I = 0; I <= 10; ++I)
	{
		for (int32 J = 0; J < (I == 0 || I == 10 ? 1 : 16); ++J)
		{
			const float Th = PI * I / 10.0f, Ph = 2.0f * PI * J / 16.0f;
			const FVector3f D(FMath::Cos(Th), FMath::Sin(Th) * FMath::Cos(Ph), FMath::Sin(Th) * FMath::Sin(Ph));
			H.Add(FVector(Ctr + D * MelonRadius(S, D)));
		}
	}
	Out.ConvexHulls.Add(MoveTemp(H));
	return true;
}

bool GenJar(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)
{
	const bool bBucket = BRData::Bool(Shape, TEXT("bucket"), false);
	const float Rad = static_cast<float>(BRData::Num(Shape, TEXT("radiusCm"), bBucket ? 14.0 : 4.6));
	const float H = static_cast<float>(BRData::Num(Shape, TEXT("heightCm"), bBucket ? 30.0 : 11.5));
	FBuilder B(2);
	JarBuilder(B, Rad, H, bBucket);
	B.ToDynamicMesh(Out.Mesh, true);
	Out.Materials.Add(BoomGenLoadMat(Shape, TEXT("bodyMaterial"), bBucket ? TEXT("/Game/BRBoom/Materials/MI_BRBoom_Bucket.MI_BRBoom_Bucket") : TEXT("/Game/BRBoom/Materials/MI_BRBoom_JarBody.MI_BRBoom_JarBody")));
	Out.Materials.Add(BoomGenLoadMat(Shape, TEXT("lidMaterial"), bBucket ? TEXT("/Game/BRBoom/Materials/MI_BRBoom_BucketLid.MI_BRBoom_BucketLid") : TEXT("/Game/BRBoom/Materials/MI_BRBoom_JarLid.MI_BRBoom_JarLid")));
	Out.VolumeCm3 = PI * Rad * Rad * H;
	TArray<FVector> Hull;
	const float Top = B.Bounds().Max.Z;
	for (int32 J = 0; J < 16; ++J)
	{
		const float A = 2.0f * PI * J / 16.0f;
		const FVector D(FMath::Cos(A), FMath::Sin(A), 0.0f);
		Hull.Add(D * (Rad - 0.6f));
		Hull.Add(D * Rad + FVector(0, 0, 0.6f));
		Hull.Add(D * Rad * (bBucket ? 1.0f : 0.92f) + FVector(0, 0, Top));
	}
	Out.ConvexHulls.Add(MoveTemp(Hull));
	return true;
}

bool GenPostStand(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)
{
	FRandomStream R(Seed * 104729 + 3);
	const float H = Range(Shape, TEXT("heightCm"), 90.0f, R);
	const FVector Top = BRData::Vec(Shape, TEXT("topCm"), FVector(42.0, 38.0, 0.0));
	const float Tt = static_cast<float>(BRData::Num(Shape, TEXT("topThickCm"), 2.6));
	const float Post = static_cast<float>(BRData::Num(Shape, TEXT("postCm"), 9.0));
	FBuilder B(1);
	StandBuilder(B, H, FVector2f(Top.X, Top.Y), Tt, Post, Seed, &Out.ConvexHulls);
	B.ToDynamicMesh(Out.Mesh, true);
	Out.Materials.Add(BoomGenLoadMat(Shape, TEXT("woodMaterial"), TEXT("/Game/BRBoom/Materials/M_BRBoom_Wood.M_BRBoom_Wood")));
	Out.VolumeCm3 = Post * Post * H + Top.X * Top.Y * Tt;
	return true;
}

bool GenBoard(UWorld* World, const TSharedPtr<FJsonObject>& Shape, int32 Seed, FBRGenerated& Out)
{
	// a wooden post stub (what a contact blast leaves of a stand's post): square section, splintered top, pivot at the
	// bottom centre. WAVE 3: spawned by UBRBoomSubsystem::ShatterStand as a static spawnable with generic destruction.
	FRandomStream R(Seed * 7907 + 11);
	const float Post = Range(Shape, TEXT("postCm"), 9.0f, R);
	const float H = FMath::Max(2.0f, Range(Shape, TEXT("heightCm"), 30.0f, R));
	const float Spl = Range(Shape, TEXT("splinterCm"), FMath::Min(6.0f, H * 0.3f), R);
	FBuilder B(1);
	StubBuilder(B, Post, H, Spl, Seed);
	B.ToDynamicMesh(Out.Mesh, true);
	Out.Materials.Add(BoomGenLoadMat(Shape, TEXT("woodMaterial"), TEXT("/Game/BRBoom/Materials/M_BRBoom_Wood.M_BRBoom_Wood")));
	Out.VolumeCm3 = static_cast<float>(MeshVolumeCm3(Out.Mesh));
	const float Hf = Post * 0.5f;
	TArray<FVector> Hull;
	for (int32 K = 0; K < 8; ++K)
	{
		Hull.Add(FVector((K & 1) ? Hf : -Hf, (K & 2) ? Hf : -Hf, (K & 4) ? H : 0.0f));
	}
	Out.ConvexHulls.Add(MoveTemp(Hull));
	return true;
}
}

BR_REGISTER_GENERATOR("watermelon", GenWatermelon)
BR_REGISTER_GENERATOR("bet_jar", GenJar)
BR_REGISTER_GENERATOR("post_stand", GenPostStand)
BR_REGISTER_GENERATOR("boom_board", GenBoard)
