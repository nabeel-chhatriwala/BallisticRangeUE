// BRDestructionFx.cpp — material-specific destruction FX + audio (agent FXTEST). Built on the CPU particle system of
// UBRFxSubsystem (ISM sprites: lit chunks / tumbling sticks / flakes, lit smoke + dust flipbooks, additive sparks + glints),
// deferred decals and Play3D (distance attenuation, air-absorption low-pass, sound-travel delay).
//
// Scaling: everything follows the energy the bullet leaves in the object (crater / ejecta volume ~ deposited energy, so
// linear sizes and speeds ~ its cube root), the impact speed (sparks only from fast jacketed hits) and the pixel
// footprint at the shooter's distance (PixScale: chips / sparks / glints stay readable through a scope at range).
//
// DATA-DRIVEN (Config/BRData/Materials/fx.json, hot-reloaded): the archetype (EBRDestMat) picks the effect FAMILY (how
// concrete spalls, how wood splinters ...); the material (FBRDestHit::MaterialId, else the actor's "BRMat=<id>" tag, else
// classify.json keywords of the struck object, else the archetype default) supplies the knobs. Lookup per key:
// the material's own "fx" / "sound" block -> its fxSet / soundSet material -> the archetype default material -> code default.
// Colours default to the material's physical data (interiorColor = freshly broken material, look.color = paint), so a new
// material in base.json gets sensible chips / dust / flakes without any FX entry. Keys: see fx.json "_doc".
// Sounds: /Game/BRDestruction/Audio/SW_dest_* (Play3D "dest_" prefix), delayed by distance / speed of sound.
//
// W2 VFX (phase 3): every hit / break reads as one event in four tiers, all driven by ONE destruction profile per material
// (fx.json "fx" + "sound" blocks, see its "_doc"):
//   1 debris   real 3D mesh chips / splinters / shards / flakes / clods / slivers (UBRFxSubsystem::EmitDebris: opaque lit,
//              worker-thread sim, collision with the struck plane + a sampled height field, restitution / friction, settling),
//              plus falling fines; layers fx.chips / splinters / flakes / shards / fines (mesh, count, size, speed, restitution,
//              friction, life, albedoK, roughness, metallic, specular, density)
//   2 sparks   velocity-stretched, exposure-compensated HDR streaks only where physically right (fx.sparks: chance, minSpeed)
//   3 dust     the puff (forward-lit flipbook with per-pixel VSM sun shadows: dark in shade, lit in shafts) + the lingering
//              haze (sprites + volumetric-fog blobs that the sun lights through holes) (fx.puff / fx.haze)
//   4 big pieces = SUBSTRATE / PIPE rigid bodies (Break / DebrisContact here; fx.debris.* = their restitution / friction /
//              family, UBRFxSubsystem::SpawnDebrisParticles turns small pieces into tier-1 particles)
// Impact marks: fx.marks "decal" (mine) or "surface" (BRDamageSurface::AddImpactMark, SURFACE's depth decals / halos).
#include "Destruction/BRDestructionFx.h"
#include "Destruction/BRDamageSurface.h"

#include "Components/DecalComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Data/BRGameData.h"
#include "Data/BRSpawnSubsystem.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/OverlapResult.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Weapon/BRFxSubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogBRDestFx, Log, All);
static TAutoConsoleVariable<int32> CVarDestFxLog(TEXT("br.destfx.Log"), 0, TEXT("Log every destruction FX event (material, energy, sizes, sound)."));
static TAutoConsoleVariable<float> CVarDestFxGain(TEXT("br.destfx.Gain"), 1.0f, TEXT("Global multiplier of destruction FX particle counts."));
static TAutoConsoleVariable<int32> CVarVfxMesh(TEXT("br.vfx.Mesh"), 1, TEXT("W2 VFX: 1 = tier-1 debris as real mesh particles, 0 = the old sprite chips (A/B)."));
static TAutoConsoleVariable<int32> CVarVfxMarks(TEXT("br.vfx.Marks"), -1, TEXT("Impact marks: -1 = per material fx.marks, 0 = always my decals, 1 = always BRDamageSurface::AddImpactMark."));

namespace BRDestFxImpl
{
using FEmit = UBRFxSubsystem::FEmit;
constexpr float GSos = 343.0f;

// Fixed physical colours (not material properties). Chunks / sticks / flakes use the lit-translucent chunk material, which
// (no self-shadowing, volumetric lighting) reads ~2x brighter than an opaque surface of the same albedo -> the material
// colours are scaled down by fx.chipK (per archetype default below).
const FLinearColor CMetal(0.45f, 0.45f, 0.47f);
const FLinearColor CBark(0.12f, 0.09f, 0.06f);
const FLinearColor COlive(0.30f, 0.33f, 0.24f);

FLinearColor Lighten(const FLinearColor& C, float K) { return C + (FLinearColor::White - C) * K; }
FLinearColor Darken(const FLinearColor& C, float K) { return C * (1.0f - K); }
float VisScale(float D) { return FMath::Clamp(1.0f + (D - 300.0f) / 5600.0f, 1.0f, 1.3f); }

// per-call multipliers from the material (game thread only: set at the top of Impact / Break / DebrisContact)
struct FKnobs
{
	float Count = 1.0f, Size = 1.0f, Speed = 1.0f, Dust = 1.0f, Linger = 1.0f, LingerLife = 1.0f;
};
FKnobs GK;
// per-call context (game thread; set at the top of Impact / Break / DebrisContact)
struct FFx;
const FFx* GX = nullptr;       // the material profile of this event
int32 GCtx = -1;               // debris collision context (UBRFxSubsystem::MakeCollisionContext)
bool GMesh = false;            // mesh debris available + enabled
bool GNoDecals = false;        // SURFACE draws the impact marks
EBRDestMat GMat = EBRDestMat::Soil;

int32 N(float X) { return FMath::Max(0, FMath::RoundToInt(X * GK.Count * CVarDestFxGain.GetValueOnGameThread())); }

UBRFxSubsystem* GetFx(UWorld* W) { return W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr; }

const TCHAR* MatName(EBRDestMat M) { return BRData::ArchetypeName(M); }

// ─── material knobs ───────────────────────────────────────────────────────────────────────────────────────────────
struct FFx
{
	EBRDestMat Mat = EBRDestMat::Soil;
	FName Id;
	TArray<TSharedPtr<FJsonObject>> Fx;    // scalar / string knob chain: own, fxSet, archetype default
	TArray<TSharedPtr<FJsonObject>> Own;   // colour chain: own, fxSet (an archetype's colour must not leak into another material)
	TArray<TSharedPtr<FJsonObject>> Snd;   // sound chain: own, soundSet, archetype default
	FLinearColor Interior = FLinearColor(0.3f, 0.3f, 0.3f);
	FLinearColor Look = COlive;
	bool bLook = false;
	float Density = 2000.0f;

	static const TSharedPtr<FJsonObject>* Find(const TArray<TSharedPtr<FJsonObject>>& L, const FString& P)
	{
		for (const TSharedPtr<FJsonObject>& O : L)
		{
			if (O.IsValid() && BRData::Get(O, P).IsValid())
			{
				return &O;
			}
		}
		return nullptr;
	}
	float Num(const TCHAR* Key, float D) const
	{
		const FString P = FString(TEXT("fx.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Fx, P);
		return O ? static_cast<float>(BRData::Num(*O, P, D)) : D;
	}
	bool Bool(const TCHAR* Key, bool D) const
	{
		const FString P = FString(TEXT("fx.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Fx, P);
		return O ? BRData::Bool(*O, P, D) : D;
	}
	FString Str(const TCHAR* Key, const FString& D) const
	{
		const FString P = FString(TEXT("fx.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Fx, P);
		return O ? BRData::Str(*O, P, D) : D;
	}
	FLinearColor Col(const TCHAR* Key, const FLinearColor& D) const
	{
		const FString P = FString(TEXT("fx.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Own, P);
		return O ? BRData::Color(*O, P, D) : D;
	}
	FString Sound(const TCHAR* Key, const FString& D) const
	{
		const FString P = FString(TEXT("sound.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Snd, P);
		return O ? BRData::Str(*O, P, D) : D;
	}
	float SoundNum(const TCHAR* Key, float D) const
	{
		const FString P = FString(TEXT("sound.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Snd, P);
		return O ? static_cast<float>(BRData::Num(*O, P, D)) : D;
	}
	TSharedPtr<FJsonValue> SoundVal(const TCHAR* Key) const
	{
		const FString P = FString(TEXT("sound.")) + Key;
		const TSharedPtr<FJsonObject>* O = Find(Snd, P);
		return O ? BRData::Get(*O, P) : nullptr;
	}
	/** fx.<layer>.<key> through the knob chain. */
	float L(const TCHAR* Layer, const TCHAR* Key, float D) const { return Num(*FString::Printf(TEXT("%s.%s"), Layer, Key), D); }
	FString LStr(const TCHAR* Layer, const TCHAR* Key, const FString& D) const { return Str(*FString::Printf(TEXT("%s.%s"), Layer, Key), D); }
	bool LHasColor(const TCHAR* Layer) const { return Find(Own, FString::Printf(TEXT("fx.%s.color"), Layer)) != nullptr; }
	FLinearColor LColor(const TCHAR* Layer, const FLinearColor& D) const { return Col(*FString::Printf(TEXT("%s.color"), Layer), D); }
	// derived colours (physical data first). Mesh debris is opaque + lit like any surface: albedo = the fresh fracture colour
	// (interiorColor x chips.albedoK); the old lit-translucent sprite chips needed chipK (~0.6-0.8) because they read ~2x bright.
	FLinearColor Chip(float DefK) const
	{
		return Col(TEXT("chipColor"), Interior * (GMesh ? Num(TEXT("chips.albedoK"), 1.0f) : Num(TEXT("chipK"), DefK)));
	}
	FLinearColor Puff(float DefLighten) const { return Col(TEXT("dustColor"), Lighten(Interior, Num(TEXT("puff.lighten"), Num(TEXT("dustLighten"), DefLighten)))); }
	FLinearColor Paint(const FLinearColor& Probed, bool bProbed) const
	{
		const FLinearColor Base = bProbed ? Probed : (bLook ? Look : COlive);
		return Col(TEXT("flakeColor"), Base * Num(TEXT("flakeK"), 0.45f));
	}
};

FFx Resolve(EBRDestMat Mat, FName Id)
{
	FFx X;
	X.Mat = Mat;
	const FBRMaterialDef& M = BRData::ResolveMaterial(Id, Mat);
	const FBRMaterialDef& A = BRData::DefaultFor(Mat);
	X.Id = M.Id;
	auto Add = [](TArray<TSharedPtr<FJsonObject>>& L, const TSharedPtr<FJsonObject>& O)
	{
		if (O.IsValid() && !L.Contains(O))
		{
			L.Add(O);
		}
	};
	Add(X.Fx, M.Json);
	Add(X.Own, M.Json);
	Add(X.Snd, M.Json);
	if (!M.FxSet.IsNone())
	{
		if (const FBRMaterialDef* S = BRData::FindMaterial(M.FxSet))
		{
			Add(X.Fx, S->Json);
			Add(X.Own, S->Json);
		}
	}
	if (!M.SoundSet.IsNone())
	{
		if (const FBRMaterialDef* S = BRData::FindMaterial(M.SoundSet))
		{
			Add(X.Snd, S->Json);
		}
	}
	if (A.Archetype == Mat)
	{
		Add(X.Fx, A.Json);
		Add(X.Snd, A.Json);
	}
	X.Interior = M.InteriorColor;
	X.Density = M.Json.IsValid() ? static_cast<float>(BRData::Num(M.Json, TEXT("density"), 2000.0)) : 2000.0f;
	if (M.Has(TEXT("look.color")))
	{
		X.Look = BRData::Color(M.Json, TEXT("look.color"), COlive);
		X.bLook = true;
	}
	GK.Count = X.Num(TEXT("count"), 1.0f);
	GK.Size = X.Num(TEXT("size"), 1.0f);
	GK.Speed = X.Num(TEXT("speed"), 1.0f);
	GK.Dust = X.Num(TEXT("dust"), 1.0f);
	GK.Linger = X.Num(TEXT("linger"), 1.0f);
	GK.LingerLife = X.Num(TEXT("lingerLife"), 1.0f);
	return X;
}

// ─── what was struck: names, actor (material tag), paint colour of the render material, from a short probe ───────
struct FLook
{
	FString Names;
	TWeakObjectPtr<AActor> Actor;
	TWeakObjectPtr<UPrimitiveComponent> Comp;
	FLinearColor Paint = COlive;
	bool bPaint = false;
	bool Has(std::initializer_list<const TCHAR*> Keys) const
	{
		for (const TCHAR* K : Keys)
		{
			if (Names.Contains(K))
			{
				return true;
			}
		}
		return false;
	}
};

FString NamesOf(const UPrimitiveComponent* C)
{
	FString S = C->GetName();
	if (const AActor* A = C->GetOwner())
	{
		S += TEXT(" ") + A->GetName();
	}
	if (const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(C))
	{
		if (Sm->GetStaticMesh())
		{
			S += TEXT(" ") + Sm->GetStaticMesh()->GetName();
		}
	}
	return S;
}

FLook Probe(UWorld* W, const FVector& P, const FVector& Nrm, const FVector& Dir)
{
	FLook L;
	if (!W)
	{
		return L;
	}
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestFxProbe), true);
	Q.bReturnFaceIndex = true;
	if (const APlayerController* Pc = W->GetFirstPlayerController())
	{
		Q.AddIgnoredActor(Pc->GetPawn());
	}
	FHitResult H;
	bool bHit = W->LineTraceSingleByChannel(H, P + Nrm * 4.0f, P - Nrm * 4.0f, ECC_Visibility, Q);
	if (!bHit)
	{
		bHit = W->LineTraceSingleByChannel(H, P - Dir * 4.0f, P + Dir * 4.0f, ECC_Visibility, Q);
	}
	if (!bHit || !H.GetComponent())
	{
		return L;
	}
	UPrimitiveComponent* C = H.GetComponent();
	L.Actor = H.GetActor();
	L.Comp = C;
	L.Names = NamesOf(C);
	UMaterialInterface* M = nullptr;
	if (H.FaceIndex >= 0)
	{
		int32 Sec = 0;
		M = C->GetMaterialFromCollisionFaceIndex(H.FaceIndex, Sec);
	}
	if (!M)
	{
		M = C->GetMaterial(0);
	}
	if (M)
	{
		L.Names += TEXT(" ") + M->GetName();
		for (const TCHAR* Pn : {TEXT("PaintColor"), TEXT("BaseColor"), TEXT("Color"), TEXT("Tint"), TEXT("BaseTint"), TEXT("Albedo")})
		{
			FLinearColor V;
			if (M->GetVectorParameterValue(FHashedMaterialParameterInfo(FName(Pn)), V))
			{
				// a white / grey / black multiplier says nothing about the paint
				const float Mx = FMath::Max3(V.R, V.G, V.B), Mn = FMath::Min3(V.R, V.G, V.B);
				const bool bNeutral = Mx > 0.45f && (Mx - Mn) < 0.12f * Mx;
				if (!bNeutral && V.GetLuminance() > 0.01f)
				{
					L.Paint = FLinearColor(FMath::Clamp(V.R, 0.0f, 1.0f), FMath::Clamp(V.G, 0.0f, 1.0f), FMath::Clamp(V.B, 0.0f, 1.0f));
					L.bPaint = true;
					break;
				}
			}
		}
	}
	L.Names = L.Names.ToLower();
	return L;
}

/** Material id of a struck object when the caller did not pass one: BRMat tag, then classify.json keywords. */
FName MaterialOfLook(const FLook& L, EBRDestMat Mat)
{
	if (L.Actor.IsValid())
	{
		if (const FBRMaterialDef* D = UBRSpawnSubsystem::MaterialOf(L.Actor.Get()))
		{
			return D->Id;
		}
	}
	if (!L.Names.IsEmpty())
	{
		if (const FBRMaterialDef* D = BRData::ClassifyByNames(L.Names))
		{
			if (D->Archetype == Mat)
			{
				return D->Id;
			}
		}
	}
	return NAME_None;
}

/** Material of whatever of archetype Mat is at a point (debris piece / broken object): BRMat tags, then keywords. */
FName MaterialNear(UWorld* W, const FVector& P, float RadiusCm, EBRDestMat Mat)
{
	TArray<FOverlapResult> Ov;
	FCollisionObjectQueryParams Obj(FCollisionObjectQueryParams::AllObjects);
	FCollisionQueryParams Q(SCENE_QUERY_STAT(BRDestFxNear), false);
	if (!W->OverlapMultiByObjectType(Ov, P, FQuat::Identity, Obj, FCollisionShape::MakeSphere(FMath::Clamp(RadiusCm, 5.0f, 60.0f)), Q))
	{
		return NAME_None;
	}
	for (const FOverlapResult& O : Ov)
	{
		const FBRMaterialDef* D = O.GetActor() ? UBRSpawnSubsystem::MaterialOf(O.GetActor()) : nullptr;
		if (!D && O.GetComponent())
		{
			D = BRData::ClassifyByNames(NamesOf(O.GetComponent()).ToLower());
		}
		if (D && D->Archetype == Mat)
		{
			return D->Id;
		}
	}
	return NAME_None;
}

// ─── per-hit scaling ──────────────────────────────────────────────────────────────────────────────────────────────
struct FK
{
	FVector P, Nrm, Dir, Rt, Wind;
	float E = 0.0f;      // impact energy J
	float Dep = 0.0f;    // energy left in the object J
	float Kc = 1.0f;     // crater / ejecta linear scale (cbrt of deposited energy, 1 = 1.5 kJ)
	float Ke = 1.0f;     // impact energy scale (1 = 2 kJ)
	float Vs = 1.0f;     // impact speed / 850 m/s
	float Pk = 1.0f;     // pixel footprint scale at the shooter's distance
	float S = 1.0f;      // smoke size scale with distance
	float HoleCm = 0.5f; // visible damage radius of this face
	float Gz = -1e9f;    // ground below
	float Delay = 0.0f;  // sound travel delay
	float DistM = 0.0f;
};

FVector RightOf(const FVector& Nrm)
{
	FVector Rt = FVector::CrossProduct(Nrm, FVector::UpVector).GetSafeNormal();
	return Rt.IsNearlyZero() ? FVector::RightVector : Rt;
}

FK Prep(UBRFxSubsystem* F, const FBRDestHit& Hit, const FBRPenetration& Pen, bool bExit, float DistM)
{
	FK K;
	K.P = Hit.PointCm;
	K.Dir = Hit.Dir.IsNearlyZero() ? FVector::ForwardVector : Hit.Dir.GetSafeNormal();
	K.Nrm = Hit.Normal.IsNearlyZero() ? -K.Dir : Hit.Normal.GetSafeNormal();
	// entry normal faces the shooter, exit normal faces along the flight
	const float Dn = FVector::DotProduct(K.Nrm, K.Dir);
	if ((!bExit && Dn > 0.0f) || (bExit && Dn < 0.0f))
	{
		K.Nrm = -K.Nrm;
	}
	K.Rt = RightOf(K.Nrm);
	K.E = FMath::Max(Hit.EnergyJ, 1.0f);
	if (bExit)
	{
		// at the exit face: what is spent breaking out ~ the spall energy, the residual drives the speed of the spray
		K.Dep = Pen.DepositedJ > 0.0f ? Pen.DepositedJ : K.E * 0.3f;
	}
	else
	{
		K.Dep = Pen.DepositedJ > 0.0f ? Pen.DepositedJ : (Pen.bPerforates ? K.E * 0.3f : K.E);
	}
	K.Kc = FMath::Clamp(FMath::Pow(FMath::Max(K.Dep, 1.0f) / 1500.0f, 1.0f / 3.0f), 0.35f, 2.6f);
	K.Ke = FMath::Clamp(FMath::Pow(K.E / 2000.0f, 1.0f / 3.0f), 0.45f, 2.2f);
	K.Vs = FMath::Clamp(Hit.SpeedMs / 850.0f, 0.15f, 1.4f);
	K.DistM = DistM;
	K.Pk = F->GetPixScale(DistM * 100.0f, 4.0f);
	K.S = VisScale(DistM);
	const float R = bExit ? Pen.ExitRadiusCm : Pen.EntryRadiusCm;
	K.HoleCm = R > 0.05f ? R : FMath::Max(Hit.DiameterM * 50.0f * 1.1f, 0.3f);
	const float G = F->GetGroundBelow(K.P, 3000.0f);
	K.Gz = G > -1e8f ? FMath::Min(G, K.P.Z) : K.P.Z - 3000.0f;
	K.Wind = F->GetWind(K.P);
	K.Delay = FMath::Max(0.01f, DistM / GSos);
	return K;
}

// ─── building blocks (sizes m, speeds m/s; the material's size / speed / dust / linger multipliers apply here) ──────
using FDebrisEmit = UBRFxSubsystem::FDebrisEmit;

/** Physical defaults of an archetype's fragments: restitution, friction, roughness, metallic, specular, rest life (s). */
struct FFrag { float Rest, Fric, Rough, Metal, Spec, Life; };
FFrag FragDefaults(EBRDestMat M)
{
	switch (M)
	{
	case EBRDestMat::Concrete: return {0.30f, 0.60f, 0.92f, 0.0f, 0.45f, 30.0f};
	case EBRDestMat::Stone: return {0.35f, 0.55f, 0.75f, 0.0f, 0.50f, 30.0f};
	case EBRDestMat::Wood: case EBRDestMat::Foliage: return {0.25f, 0.55f, 0.80f, 0.0f, 0.40f, 30.0f};
	case EBRDestMat::SheetMetal: case EBRDestMat::SteelPlate: return {0.40f, 0.35f, 0.42f, 1.0f, 0.50f, 30.0f};
	case EBRDestMat::Glass: return {0.30f, 0.30f, 0.04f, 0.0f, 1.00f, 40.0f};
	case EBRDestMat::Ceramic: return {0.35f, 0.40f, 0.35f, 0.0f, 0.60f, 30.0f};
	case EBRDestMat::Plastic: return {0.45f, 0.40f, 0.50f, 0.0f, 0.50f, 30.0f};
	case EBRDestMat::Rubber: return {0.60f, 0.80f, 0.90f, 0.0f, 0.30f, 25.0f};
	case EBRDestMat::Soft: return {0.05f, 0.90f, 0.95f, 0.0f, 0.30f, 20.0f};
	default: return {0.10f, 0.80f, 1.00f, 0.0f, 0.30f, 20.0f};
	}
}

uint8 FamilyOf(const FString& S, uint8 Def)
{
	static const TCHAR* Names[] = {TEXT("chip"), TEXT("splinter"), TEXT("shard"), TEXT("flake"), TEXT("clod"), TEXT("sliver")};
	for (uint8 I = 0; I < UE_ARRAY_COUNT(Names); ++I)
	{
		if (S.Equals(Names[I], ESearchCase::IgnoreCase))
		{
			return I;
		}
	}
	return Def;
}

/** A debris emitter for profile layer Layer (fx.<layer>.*) with the archetype's physical defaults. */
FDebrisEmit MakeDebris(const TCHAR* Layer, uint8 DefFamily)
{
	FDebrisEmit E;
	const FFrag D = FragDefaults(GMat);
	E.Family = DefFamily;
	E.Restitution = D.Rest;
	E.Friction = D.Fric;
	E.Roughness = D.Rough;
	E.Metallic = D.Metal;
	E.Specular = D.Spec;
	E.RestLife = D.Life;
	if (GX)
	{
		const FFx& X = *GX;
		E.Family = FamilyOf(X.LStr(Layer, TEXT("mesh"), TEXT("")), DefFamily);
		E.Restitution = X.L(Layer, TEXT("restitution"), E.Restitution);
		E.Friction = X.L(Layer, TEXT("friction"), E.Friction);
		E.Roughness = X.L(Layer, TEXT("roughness"), E.Roughness);
		E.Metallic = X.L(Layer, TEXT("metallic"), E.Metallic);
		E.Specular = X.L(Layer, TEXT("specular"), E.Specular);
		E.RestLife = X.L(Layer, TEXT("life"), E.RestLife);
		E.Density = X.L(Layer, TEXT("density"), X.Density);
		E.Sound = FName(*X.Sound(TEXT("debris"), TEXT("")));
	}
	return E;
}

float LK(const TCHAR* Layer, const TCHAR* Key) { return GX ? GX->L(Layer, Key, 1.0f) : 1.0f; }
FLinearColor LCol(const TCHAR* Layer, const FLinearColor& C) { return GX && GX->LHasColor(Layer) ? GX->LColor(Layer, C) : C; }

void EmitMesh(UBRFxSubsystem* F, FDebrisEmit& E, const TCHAR* Layer, const FVector& O, const FVector& Dir, int32 Count, float VMin, float VMax, float Spread,
              float SizeM, const FLinearColor& C, float ColorRand)
{
	E.Count = FMath::RoundToInt(Count * LK(Layer, TEXT("count")));
	E.SizeCm = SizeM * 100.0f * GK.Size * LK(Layer, TEXT("size"));
	E.SpeedMin = VMin * GK.Speed * LK(Layer, TEXT("speed"));
	E.SpeedMax = VMax * GK.Speed * LK(Layer, TEXT("speed"));
	E.Spread = Spread;
	E.Color = LCol(Layer, C);
	E.ColorRand = ColorRand;
	F->EmitDebris(E, O, Dir, GCtx);
}

/** Solid fragments: chips of concrete / stone / ceramic, lead, bits. */
void Chips(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMin, float VMax, float Spread, float SizeM,
           const FLinearColor& C, float Gz, float Life = 1.4f, float Bounce = 0.25f, float Stretch = 0.006f)
{
	if (GMesh)
	{
		const uint8 Def = GMat == EBRDestMat::Soil || GMat == EBRDestMat::Rubber ? UBRFxSubsystem::DClod
		                : (GMat == EBRDestMat::SheetMetal || GMat == EBRDestMat::SteelPlate ? UBRFxSubsystem::DSliver : UBRFxSubsystem::DChip);
		FDebrisEmit E = MakeDebris(TEXT("chips"), Def);
		E.SizeRand = 0.6f;
		E.SizePow = 1.8f;   // many small, a few big
		E.FlightLife = FMath::Max(4.0f, Life * 3.0f);
		if (Bounce <= 0.01f)
		{
			E.Restitution = FMath::Min(E.Restitution, 0.08f);   // sawdust / sand: no bounce
		}
		EmitMesh(F, E, TEXT("chips"), O, Dir, Count, VMin, VMax, Spread, SizeM, C, 0.18f);
		return;
	}
	SizeM *= GK.Size;
	FEmit E;
	E.Kind = UBRFxSubsystem::KChunk;
	E.Count = Count;
	E.Life = Life; E.LifeRand = 0.5f;
	E.Spread = Spread;
	E.SpeedMin = VMin * GK.Speed; E.SpeedMax = VMax * GK.Speed; E.SpeedPow = 1.6f;
	E.Size0 = SizeM; E.Size1 = SizeM * 0.9f; E.SizeRand = 0.65f;
	E.Drag = 0.6f + 0.004f / FMath::Max(SizeM, 0.001f) * 0.25f;   // small bits slow down faster
	E.Grav = 9.81f; E.Stretch = Stretch; E.GroundZ = Gz; E.Bounce = Bounce;
	E.C0 = C; E.C1 = Darken(C, 0.15f); E.ColorRand = 0.18f;
	E.FadeIn = 0.0f; E.FadePow = 0.35f;
	F->EmitFx(E, O, Dir, Rt);
}

/** Falling fines: grit that rains down from the broken face for a second (tiny mesh chips, high drag, short rest). */
void Fines(UBRFxSubsystem* F, const FVector& O, const FVector& Nrm, int32 Count, float SizeM, const FLinearColor& C)
{
	if (!GMesh || Count <= 0)
	{
		return;
	}
	FDebrisEmit E = MakeDebris(TEXT("fines"), UBRFxSubsystem::DChip);
	E.SizeRand = 0.5f;
	E.SizePow = 1.5f;
	E.Lift = FVector(0.0, 0.0, -0.7);
	E.SpinMin = 2.0f; E.SpinMax = 10.0f;
	E.Restitution = 0.1f;
	E.RestLife = GX ? GX->L(TEXT("fines"), TEXT("life"), 10.0f) : 10.0f;
	E.Sound = NAME_None;
	E.PosJitterCm = 2.0f;
	EmitMesh(F, E, TEXT("fines"), O, Nrm, Count, 0.2f, 1.6f, 1.1f, SizeM, C, 0.2f);
}

/** Puff of dust / powder: fast at birth, stalls, grows, drifts with the wind. */
void Dust(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMax, float Size0, float Size1, float Life,
          float Alpha, const FLinearColor& C, const FVector& Wind, float Gz, float Spread = 0.6f)
{
	FEmit E;
	E.Kind = UBRFxSubsystem::KPuff;
	E.Count = FMath::RoundToInt(Count * LK(TEXT("puff"), TEXT("count")));
	E.Life = Life * LK(TEXT("puff"), TEXT("life")); E.LifeRand = 0.4f;
	E.Spread = Spread;
	E.SpeedMin = VMax * 0.15f; E.SpeedMax = VMax; E.SpeedPow = 1.4f;
	const float Sk = LK(TEXT("puff"), TEXT("size"));
	// the baked puff fills ~15 % of its cell at birth and ~80 % at the end: the sprite itself grows less than the old smoke
	E.Size0 = Size0 * 2.2f * Sk; E.Size1 = Size1 * 1.15f * Sk; E.SizePow = 0.5f; E.SizeRand = 0.3f;
	E.Spin = 0.35f; E.Drag = 6.0f; E.DragLate = 1.2f; E.Buoy = 0.03f; E.Wind = Wind; E.GroundZ = Gz;
	E.C0 = E.C1 = LCol(TEXT("puff"), C);
	E.Alpha = FMath::Clamp(Alpha * GK.Dust * LK(TEXT("puff"), TEXT("opacity")), 0.0f, 1.0f); E.FadeIn = 0.0f; E.FadePow = 1.1f; E.Frame0 = 0.1f; E.FramePow = 0.55f;
	// the first ~0.1 s is a fast jet of powder: velocity-stretched streaks that round up into billows as the drag stalls them
	E.Stretch = 0.012f * LK(TEXT("puff"), TEXT("stretch"));
	E.PosJitter = Size0 * 0.4f;
	if (E.Alpha > 0.005f && E.Count > 0)
	{
		F->EmitFx(E, O, Dir, Rt);
	}
}

/** Fine powder that hangs in the air for many seconds and drifts off with the wind (concrete, plaster, stone): soft haze
 *  sprites + a volumetric-fog blob (lit by the sun with real shadows: it catches the shafts through holes). */
void Linger(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float Size0, float Size1, float Life, float Alpha,
            const FLinearColor& C, const FVector& Wind, float Gz)
{
	const FLinearColor Hc = LCol(TEXT("haze"), C);
	FEmit E;
	E.Kind = UBRFxSubsystem::KHaze;
	E.Count = FMath::RoundToInt(Count * LK(TEXT("haze"), TEXT("count")));
	E.Life = Life * GK.LingerLife * LK(TEXT("haze"), TEXT("life")); E.LifeRand = 0.35f;
	E.Spread = 0.9f;
	E.SpeedMin = 0.3f; E.SpeedMax = 2.0f; E.SpeedPow = 1.2f;
	const float Sk = LK(TEXT("haze"), TEXT("size"));
	E.Size0 = Size0 * 1.2f * Sk; E.Size1 = Size1 * 1.0f * Sk; E.SizePow = 0.55f; E.SizeRand = 0.35f;
	E.Spin = 0.12f; E.Drag = 3.0f; E.DragLate = 0.5f; E.Buoy = 0.015f; E.Wind = Wind; E.GroundZ = Gz; E.PosJitter = Size0 * 0.5f;
	E.C0 = Hc; E.C1 = Lighten(Hc, 0.05f); E.Alpha = FMath::Clamp(Alpha * GK.Linger * LK(TEXT("haze"), TEXT("opacity")), 0.0f, 1.0f); E.FadeIn = 0.15f; E.FadePow = 1.1f;
	E.Frame0 = 0.0f; E.FramePow = 1.0f;
	if (E.Alpha > 0.005f && E.Count > 0)
	{
		F->EmitFx(E, O, Dir, Rt);
		const float Fog = LK(TEXT("haze"), TEXT("fog"));
		if (Fog > 0.0f)
		{
			F->AddFogBlob(O + Dir * (Size0 * 60.0f), Size0 * 160.0f, Size1 * 110.0f, E.Life * 1.1f, E.Alpha * 0.35f * Fog, Hc);
		}
	}
}

/** Hot sparks (steel jacket on hard aggregate / steel). */
void Sparks(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMax, float Life, float SizeM, float Gz,
            int32 DirMode = 0, float Spread = 0.9f)
{
	FEmit E;
	E.Kind = UBRFxSubsystem::KSpark;
	E.Count = FMath::RoundToInt(Count * LK(TEXT("sparks"), TEXT("count")));
	E.Life = Life; E.LifeRand = 0.6f;
	E.DirMode = DirMode; E.Spread = Spread; E.ElevMin = 0.05f;
	E.SpeedMin = VMax * 0.3f; E.SpeedMax = VMax;
	// velocity-stretched streaks (head leads, ~12 ms of travel), white-yellow cooling to orange; the additive spark material
	// divides by the eye adaptation, so they read the same at noon, golden hour and overcast
	E.Size0 = SizeM; E.Size1 = SizeM * 0.6f; E.Drag = 1.2f; E.Grav = 9.81f; E.Stretch = 0.012f; E.GroundZ = Gz; E.Bounce = 0.3f;
	E.C0 = FLinearColor(1.0f, 0.86f, 0.58f) * 10.0f; E.C1 = FLinearColor(1.0f, 0.38f, 0.08f) * 6.0f; E.FadeIn = 0.0f; E.FadePow = 1.0f;
	if (E.Count > 0)
	{
		F->EmitFx(E, O, Dir, Rt);
	}
}

/** Tumbling splinters / slivers (wood, bark, plastic shards): sticks of length LenM. */
void Sticks(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMin, float VMax, float Spread, float LenM,
            float WidM, const FLinearColor& C, float Gz, float Life = 2.2f)
{
	if (GMesh)
	{
		const bool bWood = GMat == EBRDestMat::Wood || GMat == EBRDestMat::Foliage;
		const bool bStone = GMat == EBRDestMat::Concrete || GMat == EBRDestMat::Stone || GMat == EBRDestMat::Ceramic;
		const TCHAR* Layer = bWood ? TEXT("splinters") : TEXT("chips");
		FDebrisEmit E = MakeDebris(Layer, bWood ? UBRFxSubsystem::DSplinter : (bStone ? UBRFxSubsystem::DChip : UBRFxSubsystem::DSliver));
		E.SizeRand = 0.45f;
		E.SizePow = 1.3f;
		E.FlightLife = FMath::Max(5.0f, Life * 2.5f);
		E.SpinMin = 8.0f; E.SpinMax = 35.0f;
		EmitMesh(F, E, Layer, O, Dir, Count, VMin, VMax, Spread, LenM, C, 0.2f);
		return;
	}
	FEmit E;
	E.Kind = UBRFxSubsystem::KChunk;
	E.Count = Count;
	E.Life = Life; E.LifeRand = 0.5f;
	E.Spread = Spread;
	E.SpeedMin = VMin * GK.Speed; E.SpeedMax = VMax * GK.Speed; E.SpeedPow = 1.5f;
	E.Size0 = WidM * GK.Size; E.Size1 = WidM * GK.Size; E.SizeRand = 0.5f;
	E.StickLen = LenM * GK.Size; E.StickSpin = 16.0f;
	E.Drag = 0.9f; E.Grav = 9.81f; E.GroundZ = Gz; E.Bounce = 0.2f;
	E.C0 = C; E.C1 = Darken(C, 0.1f); E.ColorRand = 0.2f;
	E.FadeIn = 0.0f; E.FadePow = 0.3f;
	F->EmitFx(E, O, Dir, Rt);
}

/** Light flakes that flutter down (paint, paper, cardboard, leaves, fabric threads). */
void Flakes(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMax, float SizeM, const FLinearColor& C,
            float Gz, const FVector& Wind, float Life = 3.0f, float Spread = 1.0f)
{
	if (GMesh)
	{
		FDebrisEmit E = MakeDebris(TEXT("flakes"), UBRFxSubsystem::DFlake);
		E.SizeRand = 0.5f;
		E.Flutter = 7.0f;
		E.Restitution = 0.0f;
		E.Friction = 0.9f;
		E.Density = GX ? GX->L(TEXT("flakes"), TEXT("density"), 1200.0f) : 1200.0f;   // paint / paper / bark, not the parent material
		E.FlightLife = FMath::Max(6.0f, Life * 3.0f);
		E.SpinMin = 3.0f; E.SpinMax = 14.0f;
		E.Sound = NAME_None;
		EmitMesh(F, E, TEXT("flakes"), O, Dir, Count, VMax * 0.2f, VMax, Spread, SizeM, C, 0.15f);
		return;
	}
	FEmit E;
	E.Kind = UBRFxSubsystem::KChunk;
	E.Count = Count;
	E.Life = Life; E.LifeRand = 0.4f;
	E.Spread = Spread;
	E.SpeedMin = VMax * 0.2f * GK.Speed; E.SpeedMax = VMax * GK.Speed; E.SpeedPow = 1.3f;
	E.Size0 = SizeM * GK.Size; E.Size1 = SizeM * GK.Size; E.SizeRand = 0.5f;
	E.Drag = 5.0f; E.Grav = 9.81f; E.Flutter = 7.0f; E.Wind = Wind; E.GroundZ = Gz; E.Bounce = 0.0f;
	E.C0 = C; E.C1 = C; E.ColorRand = 0.15f;
	E.FadeIn = 0.0f; E.FadePow = 0.3f;
	F->EmitFx(E, O, Dir, Rt);
}

/** Glass: pale translucent shards + glints that catch the light while they fall and lie on the ground. */
void Shards(UBRFxSubsystem* F, const FVector& O, const FVector& Dir, const FVector& Rt, int32 Count, float VMin, float VMax, float Spread, float SizeM,
            float Gz, float Pk, const FLinearColor& C, float GlintK = 1.0f, float Alpha = 0.55f)
{
	if (GMesh)
	{
		// real shards: dark, mirror-smooth slabs that reflect the sky (Lumen reflections) + the glint sprites below
		FDebrisEmit E = MakeDebris(TEXT("shards"), UBRFxSubsystem::DShard);
		E.SizeRand = 0.6f;
		E.SizePow = 1.6f;
		E.FlightLife = 6.0f;
		E.SpinMin = 10.0f; E.SpinMax = 40.0f;
		const FLinearColor Sc = GMat == EBRDestMat::Glass ? C * (GX ? GX->L(TEXT("shards"), TEXT("albedoK"), 0.25f) : 0.25f) : C;
		EmitMesh(F, E, TEXT("shards"), O, Dir, Count, VMin, VMax, Spread, SizeM * 1.6f, Sc, 0.12f);
	}
	else
	{
		SizeM *= GK.Size;
		FEmit E;
		E.Kind = UBRFxSubsystem::KChunk;
		E.Count = Count;
		E.Life = 3.5f; E.LifeRand = 0.5f;
		E.Spread = Spread;
		E.SpeedMin = VMin * GK.Speed; E.SpeedMax = VMax * GK.Speed; E.SpeedPow = 1.4f;
		E.Size0 = SizeM; E.Size1 = SizeM; E.SizeRand = 0.7f;
		E.StickLen = SizeM * 1.6f; E.StickSpin = 22.0f;
		E.Drag = 0.5f; E.Grav = 9.81f; E.GroundZ = Gz; E.Bounce = 0.3f;
		E.C0 = C; E.C1 = C; E.ColorRand = 0.2f; E.Alpha = Alpha; E.FadeIn = 0.0f; E.FadePow = 0.5f;
		F->EmitFx(E, O, Dir, Rt);
	}
	if (GlintK > 0.0f)
	{
		FEmit G;
		G.Kind = UBRFxSubsystem::KSpark;
		G.Count = FMath::Max(1, FMath::RoundToInt(Count * 0.6f * GlintK));
		G.Life = 3.0f; G.LifeRand = 0.5f;
		G.Spread = Spread;
		G.SpeedMin = VMin * GK.Speed; G.SpeedMax = VMax * GK.Speed; G.SpeedPow = 1.4f;
		G.Size0 = G.Size1 = 0.004f * Pk; G.SizeRand = 0.4f;
		G.Drag = 0.5f; G.Grav = 9.81f; G.GroundZ = Gz; G.Bounce = 0.3f;
		G.Twinkle = 1.0f;
		G.C0 = G.C1 = FLinearColor(1.0f, 1.0f, 1.0f) * 1.6f; G.FadeIn = 0.0f; G.FadePow = 0.6f;
		F->EmitFx(G, O, Dir, Rt);
	}
}

// ─── decals ───────────────────────────────────────────────────────────────────────────────────────────────────────
/** CORE round 5: a recycled decal (BRFxSubsystem::SpawnDecal) may already wear a cleared MID of the right material: use it. */
UMaterialInstanceDynamic* DecalMid(UDecalComponent* D)
{
	if (UMaterialInstanceDynamic* Mid = Cast<UMaterialInstanceDynamic>(D->GetDecalMaterial()))
	{
		return Mid;
	}
	return D->CreateDynamicMaterialInstance();
}

UMaterialInterface* LoadMat(const TCHAR* Path)
{
	return LoadObject<UMaterialInterface>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

/** Procedural spot (M_BR_ImpactDecal): Core = solid fraction, Color linear. */
void Spot(UBRFxSubsystem* F, const FVector& P, const FVector& Nrm, float SizeCm, const FLinearColor& C, float Core, float Opacity, int32 Sort)
{
	if (GNoDecals)
	{
		return;
	}
	static TWeakObjectPtr<UMaterialInterface> M;
	if (!M.IsValid())
	{
		M = LoadMat(TEXT("/Game/BRWeapons/Materials/M_BR_ImpactDecal.M_BR_ImpactDecal"));
	}
	if (UDecalComponent* D = F->SpawnDecal(M.Get(), P, Nrm, SizeCm, 4.0f, Sort))
	{
		if (UMaterialInstanceDynamic* Mid = DecalMid(D))
		{
			Mid->SetVectorParameterValue(TEXT("Color"), C);
			Mid->SetScalarParameterValue(TEXT("Seed"), FMath::FRand());
			Mid->SetScalarParameterValue(TEXT("Core"), Core);
			Mid->SetScalarParameterValue(TEXT("Opacity"), Opacity);
		}
	}
}

/** Textured decal (an asset name of /Game/BRDestruction/FX, or a full object path). Empty name = none. */
bool TexDecal(UBRFxSubsystem* F, const FString& Name, const FVector& P, const FVector& Nrm, float SizeCm, int32 Sort, const FLinearColor* Tint = nullptr,
              float Opacity = -1.0f)
{
	if (Name.IsEmpty() || Name == TEXT("none") || GNoDecals)
	{
		return true;   // deliberately none (or SURFACE draws the marks)
	}
	const FString Path = Name.StartsWith(TEXT("/")) ? Name : FString::Printf(TEXT("/Game/BRDestruction/FX/%s.%s"), *Name, *Name);
	UMaterialInterface* M = LoadMat(*Path);
	if (!M)
	{
		return false;
	}
	// projection depth ~ size: rough / curved surfaces (rock, bark) must not clip the mark into a hard-edged square
	UDecalComponent* D = F->SpawnDecal(M, P, Nrm, SizeCm, FMath::Clamp(SizeCm * 0.35f, 3.0f, 15.0f), Sort);
	if (D && (Tint || Opacity >= 0.0f))
	{
		if (UMaterialInstanceDynamic* Mid = DecalMid(D))
		{
			if (Tint)
			{
				Mid->SetVectorParameterValue(TEXT("Tint"), *Tint);
			}
			if (Opacity >= 0.0f)
			{
				Mid->SetScalarParameterValue(TEXT("Opacity"), Opacity);
			}
		}
	}
	return D != nullptr;
}

/** The weapons' classic per-surface decal, unless SURFACE draws the marks. */
void SurfDecal(UBRFxSubsystem* F, EBRSurface S, const FVector& P, const FVector& N, float SizeCm)
{
	if (!GNoDecals)
	{
		F->AddSurfaceDecal(S, P, N, SizeCm);
	}
}

float DecalK(const FK& K, const FFx& X) { return FMath::Sqrt(FMath::Min(K.Pk, 4.0f)) * X.Num(TEXT("decalScale"), 1.0f); }   // far: bigger for the scope

void Sound(UBRFxSubsystem* F, const FString& Prefix, const FVector& P, float Vol, float Pitch, float Delay, bool bNear = false)
{
	if (Prefix.IsEmpty() || Prefix == TEXT("none"))
	{
		return;
	}
	F->Play3D(Prefix, P, Vol, Pitch * FMath::FRandRange(0.95f, 1.05f), Delay, bNear);
	if (CVarDestFxLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRDestFx, Display, TEXT("BRDESTFX sound %s vol %.2f pitch %.2f delay %.3f"), *Prefix, Vol, Pitch, Delay);
	}
}

// one bullet through several surfaces in one frame (a .308 through a pallet = 4-6 slats): the first two surfaces sound, the
// rest are part of the same crack; bursts shrink with the number of surfaces already hit this frame nearby
struct FFrameHits
{
	uint64 Frame = 0;
	FVector Pos = FVector::ZeroVector;
	int32 N = 0;
};
FFrameHits GFrameHits;

/** Cost of the FX calls (game thread ms): br.vfx.Stats prints / resets it. */
struct FFxStats
{
	int32 N = 0;
	double Sum = 0.0, Max = 0.0;
	TArray<float> All;
	void Add(double Ms) { ++N; Sum += Ms; Max = FMath::Max(Max, Ms); if (All.Num() < 20000) { All.Add(static_cast<float>(Ms)); } }
};
FFxStats GFxStats;

int32 CountFrameHit(const FVector& P)
{
	if (GFrameHits.Frame == GFrameCounter && FVector::DistSquared(GFrameHits.Pos, P) < 300.0f * 300.0f)
	{
		return ++GFrameHits.N;
	}
	GFrameHits.Frame = GFrameCounter;
	GFrameHits.Pos = P;
	GFrameHits.N = 0;
	return 0;
}

/** Extra audio layers of the profile: sound.layers = [{"bank", "volume", "pitch", "delay", "on": "hit|exit|break", "near"}]
 *  (a grit trickle after a concrete hit, splinter crackle after a wood break, a tinkle tail after glass ...). */
void SoundLayers(UBRFxSubsystem* F, const FFx& X, const TCHAR* On, const FVector& P, float Vol, float Delay)
{
	const TSharedPtr<FJsonValue> V = X.SoundVal(TEXT("layers"));
	if (!V.IsValid() || V->Type != EJson::Array)
	{
		return;
	}
	for (const TSharedPtr<FJsonValue>& E : V->AsArray())
	{
		const TSharedPtr<FJsonObject> O = E.IsValid() && E->Type == EJson::Object ? E->AsObject() : nullptr;
		if (!O.IsValid() || !BRData::Str(O, TEXT("on"), TEXT("hit")).Equals(On, ESearchCase::IgnoreCase))
		{
			continue;
		}
		Sound(F, BRData::Str(O, TEXT("bank"), TEXT("")), P, Vol * static_cast<float>(BRData::Num(O, TEXT("volume"), 0.5)),
		      static_cast<float>(BRData::Num(O, TEXT("pitch"), 1.0)), Delay + static_cast<float>(BRData::Num(O, TEXT("delay"), 0.0)), BRData::Bool(O, TEXT("near"), false));
	}
}

/** The material's impact sound ("sound.hit"), scaled by sound.volume / sound.pitch. */
void HitSound(UBRFxSubsystem* F, const FFx& X, const TCHAR* Def, const FK& K, float Vol, float Pitch = 1.0f)
{
	if (GFrameHits.Frame == GFrameCounter && GFrameHits.N >= 2)
	{
		return;
	}
	Sound(F, X.Sound(TEXT("hit"), Def), K.P, Vol * K.Ke * X.SoundNum(TEXT("volume"), 1.0f), Pitch * X.SoundNum(TEXT("pitch"), 1.0f), K.Delay);
	SoundLayers(F, X, TEXT("hit"), K.P, Vol * K.Ke * X.SoundNum(TEXT("volume"), 1.0f), K.Delay);
}

// ─── material impacts ─────────────────────────────────────────────────────────────────────────────────────────────
void ImpactConcrete(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, bool bStone)
{
	const FLinearColor Chip = X.Chip(0.62f);
	const FLinearColor Pow = X.Puff(0.55f);
	// spall: chips leave roughly along the surface normal (entry: thrown back at the shooter; exit: a cone of scab along the flight)
	const FVector Ej = bExit ? (K.Dir * 0.7f + K.Nrm * 0.3f).GetSafeNormal() : (K.Nrm * 0.85f - K.Dir * 0.15f).GetSafeNormal();
	const float Sp = FMath::Sqrt(K.Vs);
	const float ChipM = 0.0055f * FMath::Pow(K.Kc, 0.6f) * FMath::Sqrt(K.Pk);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N((bExit ? 24 : 16) + 18 * K.Kc), 2.0f, (bExit ? 9.0f : 14.0f) * Sp, bExit ? 0.75f : 0.95f, ChipM, Chip, K.Gz, 1.6f, 0.3f, 0.003f);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(24 + 16 * K.Kc), 6.0f, 22.0f * Sp, 1.0f, ChipM * 0.45f, Chip, K.Gz, 0.6f, 0.1f, 0.004f);
	// fines: grit rains down off the broken face for a second
	Fines(F, K.P + K.Nrm * 1.5f, K.Nrm, N(8 + 10 * K.Kc), 0.0028f * FMath::Sqrt(K.Pk), Chip);
	if (K.Kc > 1.2f)
	{
		// big hits knock out a few angular fragments you can see tumble and bounce (sticks: a round sprite this size reads as a ball)
		Sticks(F, K.P + K.Nrm * 2.0f, Ej, K.Rt, N(2 + 3 * (K.Kc - 1.2f)), 1.5f, 5.0f * Sp, 0.7f, 0.022f * K.Kc, 0.011f * K.Kc, Darken(Chip, 0.05f), K.Gz, 3.0f);
	}
	// sparks: a steel jacket at rifle speed on hard aggregate (more often from granite than from concrete)
	if (K.Vs > 0.7f && FMath::FRand() < X.L(TEXT("sparks"), TEXT("chance"), X.Num(TEXT("sparkChance"), bStone ? 0.55f : 0.3f)) && !bExit)
	{
		Sparks(F, K.P + K.Nrm, K.Nrm, K.Rt, N(2 + 4 * K.Vs), 16.0f, 0.18f, 0.003f * K.Pk, K.Gz);
	}
	// the puff: fast, then a slowly growing grey haze that lingers and drifts off with the wind
	Dust(F, K.P + K.Nrm * 2.0f, Ej, K.Rt, N(8 + 4 * K.Kc), 7.0f * Sp, 0.04f * K.S * K.Kc, 0.45f * K.S * K.Kc, 2.2f, bStone ? 0.4f : 0.55f, Pow, K.Wind, K.Gz);
	Linger(F, K.P + K.Nrm * (10.0f * K.Kc), Ej, K.Rt, N(2 + 2 * K.Kc), 0.15f * K.Kc * K.S, (0.6f + 0.4f * K.Kc) * K.S, 6.0f + 2.0f * K.Kc,
	       (bStone ? 0.05f : 0.1f) * FMath::Min(1.0f, 0.5f + 0.3f * K.Kc), Pow, K.Wind, K.Gz);
	// marks: the crater, radial cracks around big ones, the pale powder splash
	const float Dk = DecalK(K, X);
	const float CraterCm = FMath::Max(3.0f, K.HoleCm * 2.0f * 1.6f) * Dk;
	// freshly broken material shows its own colour (interiorColor), not a fixed light grey
	const FLinearColor CraterTint = X.Col(TEXT("craterTint"), X.Interior * X.Num(TEXT("craterTintK"), 1.25f));
	if (!TexDecal(F, X.Str(TEXT("crater"), TEXT("MI_BRD_DecalCrater")), K.P, K.Nrm, CraterCm, 2, &CraterTint))
	{
		SurfDecal(F, EBRSurface::Concrete, K.P, K.Nrm, CraterCm);
	}
	if (K.Dep > X.Num(TEXT("crackMinJ"), 1200.0f) || bExit)
	{
		TexDecal(F, X.Str(TEXT("crack"), TEXT("MI_BRD_DecalCrack")), K.P, K.Nrm, FMath::Max(8.0f, K.HoleCm * 2.0f * 3.2f) * Dk, 1);
	}
	TexDecal(F, X.Str(TEXT("powder"), TEXT("MI_BRD_DecalPowder")), K.P, K.Nrm, FMath::Max(6.0f, K.HoleCm * 2.0f * 2.6f) * Dk, 0, nullptr,
	         X.Num(TEXT("powderOpacity"), bStone ? 0.35f : 0.6f));
	if (!bExit)
	{
		HitSound(F, X, bStone ? TEXT("dest_hit_stone") : TEXT("dest_hit_concrete"), K, 1.1f);
	}
}

void ImpactWood(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, bool bTree)
{
	const FLinearColor Wood = X.Chip(0.8f);
	const FLinearColor Saw = X.Col(TEXT("sawdustColor"), Lighten(Wood, 0.1f));
	const FLinearColor Puff = X.Puff(0.3f);   // sawdust haze: tan, not white
	const float Sp = FMath::Sqrt(K.Vs);
	const float Pk = FMath::Sqrt(K.Pk);
	if (!bExit)
	{
		// entry: a neat hole with a few short splinters and sawdust blown back
		Sticks(F, K.P + K.Nrm, K.Nrm, K.Rt, N(8 + 8 * K.Kc), 1.5f, 7.0f * Sp, 0.8f, 0.018f * K.Kc * Pk, 0.0025f * Pk, Wood, K.Gz, 1.8f);
		if (bTree || X.Bool(TEXT("bark"), false))
		{
			// bark flakes from the trunk surface
			Flakes(F, K.P + K.Nrm, K.Nrm, K.Rt, N(6 + 6 * K.Kc), 4.0f * Sp, 0.012f * K.Kc * Pk, X.Col(TEXT("barkColor"), CBark), K.Gz, K.Wind, 2.5f, 0.9f);
		}
		Chips(F, K.P + K.Nrm, K.Nrm, K.Rt, N(14 + 10 * K.Kc), 2.0f, 8.0f * Sp, 0.9f, 0.003f * Pk, Saw, K.Gz, 0.9f, 0.0f, 0.004f);
		Dust(F, K.P + K.Nrm * 1.5f, K.Nrm, K.Rt, N(5 + 3 * K.Kc), 4.5f * Sp, 0.03f * K.S * K.Kc, 0.28f * K.S * K.Kc, 1.6f, 0.25f, Puff, K.Wind, K.Gz);
		if (!TexDecal(F, X.Str(TEXT("hole"), TEXT("")), K.P, K.Nrm, FMath::Max(2.5f, K.HoleCm * 2.0f * 2.4f) * DecalK(K, X), 2) || X.Str(TEXT("hole"), TEXT("")).IsEmpty())
		{
			SurfDecal(F, EBRSurface::Wood, K.P, K.Nrm, FMath::Max(2.5f, K.HoleCm * 2.0f * 2.4f) * DecalK(K, X));
		}
		HitSound(F, X, TEXT("dest_hit_wood"), K, 1.0f, bTree ? 0.88f : 1.0f);
	}
	else
	{
		// exit: torn fibres - long splinters and a spray of sawdust along the flight, a ragged bigger hole
		Sticks(F, K.P + K.Nrm, K.Dir, K.Rt, N(14 + 16 * K.Kc), 3.0f, 16.0f * Sp, 0.55f, 0.04f * K.Kc * Pk, 0.004f * Pk, Lighten(Wood, 0.06f), K.Gz, 2.4f);
		Sticks(F, K.P + K.Nrm, K.Dir, K.Rt, N(10 + 10 * K.Kc), 2.0f, 9.0f * Sp, 0.8f, 0.015f * K.Kc * Pk, 0.0025f * Pk, Wood, K.Gz, 2.0f);
		Chips(F, K.P + K.Nrm, K.Dir, K.Rt, N(24 + 16 * K.Kc), 3.0f, 14.0f * Sp, 0.6f, 0.003f * Pk, Saw, K.Gz, 1.0f, 0.0f, 0.004f);
		Dust(F, K.P + K.Dir * 4.0f, K.Dir, K.Rt, N(7 + 4 * K.Kc), 7.0f * Sp, 0.04f * K.S * K.Kc, 0.4f * K.S * K.Kc, 2.0f, 0.3f, Puff, K.Wind, K.Gz, 0.45f);
		SurfDecal(F, EBRSurface::Wood, K.P, K.Nrm, FMath::Max(3.5f, K.HoleCm * 2.0f * 2.8f) * DecalK(K, X));
	}
}

void ImpactSheet(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, const FLook& L, float SpeedMs)
{
	const float Pk = FMath::Sqrt(K.Pk);
	// paint knocked off around the hole flutters down; bare zinc / steel slivers fly
	const FVector Ej = bExit ? K.Dir : K.Nrm;
	Flakes(F, K.P + K.Nrm, Ej, K.Rt, N(4 + 5 * K.Kc), 3.5f, 0.0045f * FMath::Sqrt(K.Kc) * Pk, X.Paint(L.Paint, L.bPaint), K.Gz, K.Wind, 2.5f, 0.9f);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(bExit ? 12 + 8 * K.Kc : 5 + 4 * K.Kc), 4.0f, 22.0f * FMath::Sqrt(K.Vs), bExit ? 0.55f : 0.9f, 0.003f * Pk, X.Chip(0.72f), K.Gz,
	      0.8f, 0.35f, 0.008f);
	// sparks only from a fast jacketed bullet (a 9 mm at 360 m/s does not spark on mild steel; aluminium hardly sparks)
	if (SpeedMs > X.L(TEXT("sparks"), TEXT("minSpeed"), X.Num(TEXT("sparkMinSpeed"), 600.0f)) && FMath::FRand() < X.L(TEXT("sparks"), TEXT("chance"), X.Num(TEXT("sparkChance"), 0.75f)))
	{
		Sparks(F, K.P + K.Nrm, bExit ? K.Dir : K.Nrm, K.Rt, N(3 + 6 * (K.Vs - 0.7f) * 2.0f), 18.0f, 0.15f, 0.0025f * K.Pk, K.Gz);
		F->FlashImpactLight(K.P + K.Nrm * 10.0f, 150.0f, 2500.0f * K.Vs, FLinearColor(1.0f, 0.8f, 0.55f));
	}
	Dust(F, K.P + K.Nrm * 1.5f, Ej, K.Rt, N(3 + 2 * K.Kc), 3.0f, 0.03f * K.S * K.Kc, 0.2f * K.S * K.Kc, 1.2f, 0.22f, X.Col(TEXT("dustColor"), FLinearColor(0.7f, 0.7f, 0.68f)),
	     K.Wind, K.Gz);
	// bright bare-metal ring where the paint is gone + the dark hole
	const float Hole = FMath::Max(0.45f, K.HoleCm) * DecalK(K, X);
	if (!TexDecal(F, X.Str(TEXT("hole"), TEXT("MI_BRD_DecalMetalHole")), K.P, K.Nrm, Hole * 2.0f * 2.8f, 2))
	{
		Spot(F, K.P, K.Nrm, Hole * 2.0f * 3.0f, FLinearColor(0.62f, 0.62f, 0.64f), 0.0f, 1.0f, 1);
		Spot(F, K.P, K.Nrm, Hole * 2.0f * 1.5f, FLinearColor(0.01f, 0.01f, 0.01f), 0.6f, 1.0f, 2);
	}
	if (!bExit)
	{
		// thin, hollow: the sheet rings like a drum (louder from big bullets)
		HitSound(F, X, TEXT("dest_hit_sheet"), K, 1.15f, FMath::FRandRange(0.9f, 1.1f));
	}
}

void ImpactSteel(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit)
{
	if (!bExit)
	{
		// hard steel: lead splash disc, flash, sparks, grey puff (the weapons impact), plus the ring
		F->bSuppressDecals = GNoDecals;   // LEAD: SURFACE draws the lead splash; no second decal
		F->Impact(EBRSurface::Steel, K.P, K.Nrm, K.Dir, K.DistM, K.E);
		F->bSuppressDecals = false;
		HitSound(F, X, TEXT("steel_ring"), K, 1.5f, FMath::FRandRange(0.85f, 1.0f));
		if (GMesh)
		{
			// what is left of the bullet: torn jacket / lead fragments fall off the face (hot for a moment)
			FDebrisEmit E = MakeDebris(TEXT("chips"), UBRFxSubsystem::DSliver);
			E.Heat = 0.6f; E.HeatDecay = 4.0f;
			E.Metallic = 1.0f; E.Roughness = 0.45f;
			E.SizeRand = 0.5f;
			E.FlightLife = 5.0f;
			EmitMesh(F, E, TEXT("chips"), K.P + K.Nrm * 1.5f, K.Nrm, N(3 + 3 * K.Kc), 1.0f, 5.0f, 1.3f, 0.006f * FMath::Sqrt(K.Pk),
			         FLinearColor(0.42f, 0.40f, 0.36f), 0.2f);
		}
		return;
	}
	// AP-class perforation: a cone of hot spall fragments behind the plate
	Sparks(F, K.P + K.Nrm, K.Dir, K.Rt, N(20 + 20 * K.Kc), 40.0f, 0.3f, 0.004f * K.Pk, K.Gz, 0, 0.6f);
	if (GMesh)
	{
		// hot spall: steel fragments glowing orange for a moment
		FDebrisEmit E = MakeDebris(TEXT("chips"), UBRFxSubsystem::DChip);
		E.Heat = 1.0f; E.HeatDecay = 2.5f;
		E.SizeRand = 0.6f; E.SizePow = 1.8f;
		E.FlightLife = 5.0f;
		EmitMesh(F, E, TEXT("chips"), K.P + K.Nrm, K.Dir, N(16 + 10 * K.Kc), 10.0f, 60.0f, 0.55f, 0.004f * FMath::Sqrt(K.Pk), X.Chip(0.72f), 0.15f);
	}
	else
	{
		Chips(F, K.P + K.Nrm, K.Dir, K.Rt, N(16 + 10 * K.Kc), 10.0f, 60.0f, 0.55f, 0.004f * FMath::Sqrt(K.Pk), X.Chip(0.72f), K.Gz, 0.6f, 0.3f, 0.01f);
	}
	Dust(F, K.P + K.Dir * 3.0f, K.Dir, K.Rt, N(5), 5.0f, 0.04f * K.S, 0.3f * K.S, 1.6f, 0.4f, FLinearColor(0.72f, 0.71f, 0.68f), K.Wind, K.Gz, 0.5f);
	Spot(F, K.P, K.Nrm, FMath::Max(1.2f, K.HoleCm * 2.0f * 1.8f), FLinearColor(0.02f, 0.02f, 0.02f), 0.55f, 1.0f, 2);
}

void ImpactGlass(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit)
{
	const FLinearColor C = X.Chip(0.8f);
	const FLinearColor Pow = X.Puff(0.75f);
	const float Glint = X.L(TEXT("shards"), TEXT("glints"), X.Num(TEXT("glints"), 1.0f));
	if (!bExit)
	{
		// entry: a puff of white glass powder and a few slivers blown back; the cone of fragments leaves the far side
		Shards(F, K.P + K.Nrm, K.Nrm, K.Rt, N(6 + 6 * K.Kc), 1.0f, 5.0f, 0.9f, 0.004f * FMath::Sqrt(K.Pk), K.Gz, K.Pk, C, 0.8f * Glint);
		Dust(F, K.P + K.Nrm, K.Nrm, K.Rt, N(3), 2.0f, 0.02f * K.S, 0.15f * K.S, 0.9f, 0.3f, Pow, K.Wind, K.Gz);
		TexDecal(F, X.Str(TEXT("crack"), TEXT("MI_BRD_DecalGlassCrack")), K.P, K.Nrm, FMath::Max(10.0f, 14.0f * K.Kc), 1);
		HitSound(F, X, TEXT("dest_hit_glass"), K, 1.0f);
	}
	else
	{
		Shards(F, K.P + K.Nrm, K.Dir, K.Rt, N(24 + 24 * K.Kc), 2.0f, 9.0f * FMath::Sqrt(K.Vs), 0.6f, 0.006f * FMath::Sqrt(K.Pk), K.Gz, K.Pk, C, Glint);
		Dust(F, K.P + K.Dir * 2.0f, K.Dir, K.Rt, N(3), 3.0f, 0.02f * K.S, 0.18f * K.S, 1.0f, 0.25f, Pow, K.Wind, K.Gz, 0.5f);
		Sound(F, X.Sound(TEXT("exit"), TEXT("dest_tinkle")), K.P + K.Dir * 50.0f, 0.5f, 1.0f, K.Delay + 0.35f);   // the shards land
	}
}

void ImpactCeramic(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, const FLook& L)
{
	const FLinearColor C = L.bPaint ? L.Paint * 0.7f : X.Chip(0.7f);
	const FVector Ej = bExit ? K.Dir : K.Nrm;
	const float Pk = FMath::Sqrt(K.Pk);
	Shards(F, K.P + K.Nrm, Ej, K.Rt, N(10 + 12 * K.Kc), 1.5f, 8.0f, bExit ? 0.6f : 0.9f, 0.006f * K.Kc * Pk, K.Gz, K.Pk, C, X.L(TEXT("shards"), TEXT("glints"), X.Num(TEXT("glints"), 0.25f)), 1.0f);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(16 + 8 * K.Kc), 3.0f, 12.0f, 0.9f, 0.0025f * Pk, Lighten(C, 0.1f), K.Gz, 0.8f, 0.2f);
	Fines(F, K.P + K.Nrm, K.Nrm, N(6 + 4 * K.Kc), 0.002f * Pk, Lighten(C, 0.1f));
	Dust(F, K.P + K.Nrm * 1.5f, Ej, K.Rt, N(4 + 2 * K.Kc), 4.0f, 0.03f * K.S, 0.28f * K.S * K.Kc, 1.6f, 0.4f, X.Puff(0.5f), K.Wind, K.Gz);
	if (!bExit)
	{
		TexDecal(F, X.Str(TEXT("crack"), TEXT("MI_BRD_DecalCrack")), K.P, K.Nrm, FMath::Max(6.0f, K.HoleCm * 2.0f * 3.0f) * DecalK(K, X), 1);
		HitSound(F, X, TEXT("dest_hit_ceramic"), K, 0.9f);
	}
}

void ImpactPlastic(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, const FLook& L)
{
	const FLinearColor C = L.bPaint ? L.Paint * 0.6f : (X.bLook ? X.Look * 0.6f : X.Chip(0.4f));
	const FVector Ej = bExit ? K.Dir : K.Nrm;
	const float Pk = FMath::Sqrt(K.Pk);
	// polymer: a clean punch, a few sharp curled bits and white stress-whitened dust; no sparks, little powder
	Sticks(F, K.P + K.Nrm, Ej, K.Rt, N(bExit ? 8 + 6 * K.Kc : 4 + 3 * K.Kc), 2.0f, 8.0f, 0.8f, 0.012f * K.Kc * Pk, 0.004f * Pk, C, K.Gz, 2.0f);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(8 + 6 * K.Kc), 2.0f, 8.0f, 0.9f, 0.003f * Pk, Lighten(C, 0.2f), K.Gz, 0.8f, 0.4f);
	Dust(F, K.P + K.Nrm, Ej, K.Rt, N(2), 2.0f, 0.02f * K.S, 0.12f * K.S, 0.8f, 0.2f, X.Col(TEXT("dustColor"), FLinearColor(0.9f, 0.9f, 0.9f)), K.Wind, K.Gz);
	Spot(F, K.P, K.Nrm, FMath::Max(1.0f, K.HoleCm * 2.0f * 1.4f) * DecalK(K, X), FLinearColor(0.015f, 0.015f, 0.015f), 0.55f, 1.0f, 2);
	TexDecal(F, X.Str(TEXT("stress"), TEXT("MI_BRD_DecalStress")), K.P, K.Nrm, FMath::Max(4.0f, K.HoleCm * 2.0f * 3.5f) * DecalK(K, X), 1);
	if (!bExit)
	{
		HitSound(F, X, TEXT("dest_hit_plastic"), K, 0.9f);
	}
}

void ImpactRubber(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, const FLook& L)
{
	const FVector Ej = bExit ? K.Dir : K.Nrm;
	const float Pk = FMath::Sqrt(K.Pk);
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(6 + 4 * K.Kc), 1.5f, 6.0f, 0.8f, 0.004f * Pk, X.Chip(0.5f), K.Gz, 1.4f, 0.5f, 0.0f);
	Dust(F, K.P + K.Nrm, Ej, K.Rt, N(2), 2.0f, 0.02f * K.S, 0.12f * K.S, 0.8f, 0.15f, X.Col(TEXT("dustColor"), FLinearColor(0.35f, 0.34f, 0.33f)), K.Wind, K.Gz);
	Spot(F, K.P, K.Nrm, FMath::Max(0.8f, K.HoleCm * 2.0f * 1.2f), FLinearColor(0.005f, 0.005f, 0.005f), 0.5f, 1.0f, 2);
	const bool bTyre = X.Bool(TEXT("airJet"), L.Has({TEXT("tyre"), TEXT("tire"), TEXT("wheel")}));
	if (!bExit)
	{
		HitSound(F, X, TEXT("dest_hit_rubber"), K, 0.9f);
		if (bTyre)
		{
			// the tyre deflates: a jet of air (carries talc / dust out of the hole) and a hiss that dies away
			FEmit E;
			E.Kind = UBRFxSubsystem::KSmoke;
			E.Life = 0.9f; E.LifeRand = 0.4f; E.Spread = 0.25f;
			E.SpeedMin = 4.0f; E.SpeedMax = 9.0f; E.Size0 = 0.02f; E.Size1 = 0.18f; E.SizePow = 0.5f;
			E.Drag = 6.0f; E.DragLate = 2.0f; E.Wind = K.Wind; E.GroundZ = K.Gz;
			E.C0 = E.C1 = FLinearColor(0.8f, 0.79f, 0.76f); E.Alpha = 0.12f; E.FadeIn = 0.05f; E.FadePow = 1.4f; E.Frame0 = 0.1f;
			F->AddStream(E, K.P + K.Nrm * 1.5f, K.Nrm, K.Rt, 14.0f, X.Num(TEXT("airJetS"), 4.0f), 1.6f);
			Sound(F, X.Sound(TEXT("air"), TEXT("dest_air_hiss")), K.P, 0.8f, 1.0f, K.Delay + 0.02f);
		}
	}
}

void ImpactSoft(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit, const FLook& L)
{
	const FVector Ej = bExit ? K.Dir : K.Nrm;
	const float Pk = FMath::Sqrt(K.Pk);
	// sub-kind: fx.kind (sand | fabric | paper), else guessed from the object's names
	FString Kind = X.Str(TEXT("kind"), TEXT(""));
	if (Kind.IsEmpty())
	{
		Kind = L.Has({TEXT("paper"), TEXT("cardboard"), TEXT("carton"), TEXT("box"), TEXT("book"), TEXT("target")}) ? TEXT("paper")
		     : L.Has({TEXT("tarp"), TEXT("fabric"), TEXT("cloth"), TEXT("tent"), TEXT("canvas"), TEXT("flag"), TEXT("net"), TEXT("cover")}) ? TEXT("fabric")
		     : TEXT("sand");
	}
	if (Kind == TEXT("paper"))
	{
		const FLinearColor C = X.Chip(0.65f);
		Flakes(F, K.P + K.Nrm, Ej, K.Rt, N(8 + 8 * K.Kc), 3.0f, 0.01f * Pk, C, K.Gz, K.Wind, 3.5f, 0.8f);
		Dust(F, K.P + Ej * 2.0f, Ej, K.Rt, N(3), 3.0f, 0.03f * K.S, 0.22f * K.S, 1.2f, 0.3f, X.Puff(0.4f), K.Wind, K.Gz, 0.5f);
		Spot(F, K.P, K.Nrm, FMath::Max(1.0f, K.HoleCm * 2.0f * 1.3f), FLinearColor(0.02f, 0.018f, 0.015f), 0.6f, 1.0f, 2);
		if (!bExit)
		{
			HitSound(F, X, TEXT("dest_hit_paper"), K, 0.8f);
		}
		return;
	}
	if (Kind == TEXT("fabric"))
	{
		// tarp / canvas: a snap, threads and a little fibre puff; the cloth itself flutters (mesh / physics side)
		Flakes(F, K.P + K.Nrm, Ej, K.Rt, N(5 + 4 * K.Kc), 2.5f, 0.004f * Pk, X.Paint(L.Paint, L.bPaint), K.Gz, K.Wind, 2.5f, 0.8f);
		Dust(F, K.P + Ej * 2.0f, Ej, K.Rt, N(2), 2.0f, 0.02f * K.S, 0.15f * K.S, 0.9f, 0.2f, X.Puff(0.6f), K.Wind, K.Gz, 0.5f);
		Spot(F, K.P, K.Nrm, FMath::Max(1.0f, K.HoleCm * 2.0f * 1.3f), FLinearColor(0.01f, 0.01f, 0.01f), 0.6f, 1.0f, 2);
		if (!bExit)
		{
			HitSound(F, X, TEXT("dest_hit_fabric"), K, 0.8f);
		}
		return;
	}
	// sandbag / sack (default soft): the fill sprays out of the hole, then trickles for a few seconds
	const FLinearColor Sand = X.Col(TEXT("fillColor"), X.Chip(0.8f));
	Chips(F, K.P + K.Nrm, Ej, K.Rt, N(30 + 20 * K.Kc), 1.5f, 7.0f * FMath::Sqrt(K.Vs), bExit ? 0.5f : 0.8f, 0.0025f * Pk, Sand, K.Gz, 1.2f, 0.0f, 0.004f);
	Dust(F, K.P + Ej * 2.0f, Ej, K.Rt, N(6 + 3 * K.Kc), 4.0f * FMath::Sqrt(K.Vs), 0.04f * K.S * K.Kc, 0.4f * K.S * K.Kc, 2.0f, 0.5f, X.Puff(0.5f), K.Wind, K.Gz, 0.6f);
	const float Trickle = X.Num(TEXT("trickle"), 1.0f);
	if (Trickle > 0.0f)
	{
		FEmit E;
		E.Kind = UBRFxSubsystem::KChunk;
		E.Life = 1.6f; E.LifeRand = 0.3f; E.Spread = 0.35f;
		E.Lift = FVector(0.0f, -0.6f, 0.0f);   // pours down out of the hole
		E.SpeedMin = 0.2f; E.SpeedMax = 0.9f;
		E.Size0 = E.Size1 = 0.003f * Pk; E.SizeRand = 0.5f;
		E.Drag = 0.3f; E.Grav = 9.81f; E.GroundZ = K.Gz; E.Stretch = 0.01f;
		E.C0 = Sand; E.C1 = Darken(Sand, 0.1f); E.ColorRand = 0.15f; E.FadeIn = 0.0f; E.FadePow = 0.2f;
		F->AddStream(E, K.P + K.Nrm * 0.5f, K.Nrm, K.Rt, 90.0f * K.Kc * Trickle, X.Num(TEXT("trickleS"), 6.0f), 2.2f);
	}
	Spot(F, K.P, K.Nrm, FMath::Max(1.2f, K.HoleCm * 2.0f * 1.5f), FLinearColor(0.03f, 0.025f, 0.018f), 0.5f, 1.0f, 2);
	if (!bExit)
	{
		HitSound(F, X, TEXT("dest_hit_sand"), K, 1.0f);
		if (Trickle > 0.0f)
		{
			Sound(F, X.Sound(TEXT("pour"), TEXT("dest_sand_pour")), K.P, 0.35f, 1.0f, K.Delay + 0.05f, true);
		}
	}
}

void ImpactSoil(UBRFxSubsystem* F, const FFx& X, const FK& K, bool bExit)
{
	if (bExit)
	{
		return;
	}
	F->Impact(EBRSurface::Dirt, K.P, K.Nrm, K.Dir, K.DistM, K.E);
	Sound(F, X.Sound(TEXT("hit"), TEXT("dirt_thud")), K.P, 1.2f * X.SoundNum(TEXT("volume"), 1.0f), X.SoundNum(TEXT("pitch"), 1.0f), K.Delay);
}
} // namespace BRDestFxImpl

namespace BRDestFx
{
using namespace BRDestFxImpl;

void Impact(UWorld* World, EBRDestMat Mat, const FBRDestHit& Hit, const FBRPenetration& Pen, bool bExit, float DistM)
{
	UBRFxSubsystem* F = GetFx(World);
	if (!F || !World->IsGameWorld())
	{
		return;
	}
	const double T0 = FPlatformTime::Seconds();
	const FK K = Prep(F, Hit, Pen, bExit, DistM);
	const FLook L = Probe(World, K.P, K.Nrm, K.Dir);
	const double T1 = FPlatformTime::Seconds();
	const FName MatId = Hit.MaterialId.IsNone() ? MaterialOfLook(L, Mat) : Hit.MaterialId;
	const FFx X = Resolve(Mat, MatId);
	const int32 SameFrame = CountFrameHit(K.P);
	GK.Count /= FMath::Sqrt(1.0f + 0.5f * SameFrame);
	// W2 VFX: profile + debris context for this event
	GX = &X;
	GMat = Mat;
	GMesh = CVarVfxMesh.GetValueOnGameThread() != 0;
	GCtx = GMesh ? F->MakeCollisionContext(K.P, K.Nrm, 150.0f, 160.0f, K.Gz) : -1;
	GMesh = GMesh && GCtx >= 0;
	const double T2 = FPlatformTime::Seconds();
	// impact marks: SURFACE's depth decals / halos when it handles this material (surface.json), else my decals;
	// fx.marks "decal" / "surface" forces one side, br.vfx.Marks 0 / 1 overrides everything
	const FBRMaterialDef* MDef = BRData::FindMaterial(X.Id);
	const int32 MarksCv = CVarVfxMarks.GetValueOnGameThread();
	const FString MarksKey = X.Str(TEXT("marks"), TEXT("auto"));
	GNoDecals = MDef && (MarksCv == 1 || (MarksCv < 0 && (MarksKey.Equals(TEXT("surface"), ESearchCase::IgnoreCase) ||
	                                                      (!MarksKey.Equals(TEXT("decal"), ESearchCase::IgnoreCase) && BRDamageSurface::HandlesImpactMarks(*MDef)))));
	if (GNoDecals)
	{
		FBRDestHit H = Hit;
		H.MaterialId = X.Id;
		BRDamageSurface::AddImpactMark(World, *MDef, H, Pen, bExit, DistM, L.Comp.Get());
	}
	if (bExit)
	{
		SoundLayers(F, X, TEXT("exit"), K.P, K.Ke * X.SoundNum(TEXT("volume"), 1.0f), K.Delay);
	}
	switch (Mat)
	{
	case EBRDestMat::SteelPlate: ImpactSteel(F, X, K, bExit); break;
	case EBRDestMat::SheetMetal: ImpactSheet(F, X, K, bExit, L, Hit.SpeedMs); break;
	case EBRDestMat::Wood: ImpactWood(F, X, K, bExit, false); break;
	case EBRDestMat::Foliage: ImpactWood(F, X, K, bExit, true); break;
	case EBRDestMat::Concrete: ImpactConcrete(F, X, K, bExit, false); break;
	case EBRDestMat::Stone: ImpactConcrete(F, X, K, bExit, true); break;
	case EBRDestMat::Glass: ImpactGlass(F, X, K, bExit); break;
	case EBRDestMat::Ceramic: ImpactCeramic(F, X, K, bExit, L); break;
	case EBRDestMat::Plastic: ImpactPlastic(F, X, K, bExit, L); break;
	case EBRDestMat::Rubber: ImpactRubber(F, X, K, bExit, L); break;
	case EBRDestMat::Soft: ImpactSoft(F, X, K, bExit, L); break;
	case EBRDestMat::Soil: ImpactSoil(F, X, K, bExit); break;
	default: break;
	}
	F->FlushFx();
	GK = FKnobs();
	GX = nullptr;
	GCtx = -1;
	GNoDecals = false;
	const double Ms = (FPlatformTime::Seconds() - T0) * 1000.0;
	GFxStats.Add(Ms);
	if (CVarDestFxLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRDestFx, Display, TEXT("BRDESTFX impact %s/%s %s E %.0f J dep %.0f J v %.0f m/s hole %.2f cm dist %.1f m kc %.2f pk %.2f look '%s' | %.2f ms (probe %.2f ctx+resolve %.2f emit %.2f), %d parts, %d debris"),
		       MatName(Mat), *X.Id.ToString(), bExit ? TEXT("exit") : TEXT("entry"), K.E, K.Dep, Hit.SpeedMs, K.HoleCm, DistM, K.Kc, K.Pk, *L.Names.Left(60),
		       Ms, (T1 - T0) * 1000.0, (T2 - T1) * 1000.0, (FPlatformTime::Seconds() - T2) * 1000.0, F->GetParticleCount(), F->GetDebrisCount());
	}
}

void Break(UWorld* World, EBRDestMat Mat, const FVector& PosCm, float SizeCm, FName MaterialId)
{
	UBRFxSubsystem* F = GetFx(World);
	if (!F || !World->IsGameWorld())
	{
		return;
	}
	// several pieces of one object breaking in the same frame (a pane into 11 shards, a blast): one material lookup, one
	// crash sound (plus one more), and the particle bursts shrink with the number of pieces (it is one event, not N)
	static uint64 LastFrame = 0;
	static FVector LastPos = FVector::ZeroVector;
	static EBRDestMat LastMat = EBRDestMat::Soil;
	static FName LastId;
	static int32 SameFrame = 0;
	const bool bSame = LastFrame == GFrameCounter && LastMat == Mat && FVector::DistSquared(LastPos, PosCm) < 400.0f * 400.0f;
	SameFrame = bSame ? SameFrame + 1 : 0;
	if (!bSame)
	{
		LastId = MaterialId.IsNone() ? MaterialNear(World, PosCm, SizeCm, Mat) : MaterialId;
		LastFrame = GFrameCounter;
		LastPos = PosCm;
		LastMat = Mat;
	}
	const FFx X = Resolve(Mat, LastId);
	GK.Count /= FMath::Sqrt(1.0f + SameFrame);
	const bool bBreakSound = SameFrame < 2;
	const double T0 = FPlatformTime::Seconds();
	GX = &X;
	GMat = Mat;
	GMesh = CVarVfxMesh.GetValueOnGameThread() != 0;
	// sizes ~ what broke (m); counts ~ its surface, capped
	const float Sz = FMath::Clamp(SizeCm / 100.0f, 0.03f, 4.0f);
	const float Sq = FMath::Sqrt(Sz);
	const FVector L = F->GetListenerPos();
	const float DistM = FVector::Dist(L, PosCm) / 100.0f;
	const float Delay = FMath::Max(0.01f, DistM / GSos);
	const float Pk = F->GetPixScale(DistM * 100.0f, 4.0f);
	const float Ps = FMath::Sqrt(Pk);
	const float S = VisScale(DistM);
	const float G = F->GetGroundBelow(PosCm + FVector(0, 0, 10.0f), 3000.0f);
	const float Gz = G > -1e8f ? FMath::Min(G, PosCm.Z) : PosCm.Z - 3000.0f;
	const FVector Wind = F->GetWind(PosCm);
	const FVector Up = FVector::UpVector;
	const FVector Rt = FVector::RightVector;
	// pieces fall from where the object was: height field only (no struck plane), wider for big objects
	GCtx = GMesh ? F->MakeCollisionContext(PosCm, Up, 0.0f, FMath::Clamp(150.0f + SizeCm, 150.0f, 400.0f), Gz) : -1;
	GMesh = GMesh && GCtx >= 0;
	const float Vol = FMath::Clamp(0.45f + 0.55f * Sq, 0.3f, 1.8f) * X.SoundNum(TEXT("volume"), 1.0f);
	const float Pitch = FMath::Clamp(FMath::Pow(0.3f / Sz, 0.12f), 0.75f, 1.3f) * X.SoundNum(TEXT("pitch"), 1.0f);   // big things sound lower
	if (bBreakSound)
	{
		SoundLayers(F, X, TEXT("break"), PosCm, Vol, Delay);
	}
	switch (Mat)
	{
	case EBRDestMat::Concrete:
	case EBRDestMat::Stone:
	{
		const bool bStone = Mat == EBRDestMat::Stone;
		const FLinearColor Chip = X.Chip(0.62f);
		const FLinearColor Pow = X.Puff(0.55f);
		Sticks(F, PosCm, Up, Rt, N(FMath::Min(30 + 70 * Sz, 160.0f)), 1.0f, 5.0f + 2.0f * Sq, 1.3f, 0.016f * Ps * FMath::Clamp(Sq, 0.5f, 1.5f),
		       0.009f * Ps * FMath::Clamp(Sq, 0.5f, 1.5f), Chip, Gz, 2.2f);
		Chips(F, PosCm, Up, Rt, N(FMath::Min(20 + 40 * Sz, 100.0f)), 1.0f, 4.0f, 1.4f, 0.004f * Ps, Lighten(Chip, 0.08f), Gz, 1.4f, 0.1f);
		Dust(F, PosCm, Up, Rt, N(FMath::Min(8 + 14 * Sz, 40.0f)), 2.5f + 1.5f * Sq, 0.15f * Sq * S, (0.8f + 0.6f * Sz) * S, 3.5f, 0.55f, Pow, Wind, Gz, 1.4f);
		Linger(F, PosCm + FVector(0, 0, 30.0f * Sq), Up, Rt, N(FMath::Min(4 + 6 * Sz, 18.0f)), 0.3f * Sq * S, (1.2f + 0.8f * Sz) * S, 9.0f + 3.0f * Sq,
		       bStone ? 0.08f : 0.16f, Pow, Wind, Gz);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_concrete")), PosCm, Vol, Pitch * (bStone ? 0.9f : 1.0f), Delay);
		break;
	}
	case EBRDestMat::Wood:
	case EBRDestMat::Foliage:
	{
		const FLinearColor Wood = X.Chip(0.8f);
		Sticks(F, PosCm, Up, Rt, N(FMath::Min(20 + 50 * Sz, 120.0f)), 1.0f, 6.0f, 1.3f, 0.05f * FMath::Clamp(Sq, 0.5f, 1.5f) * Ps, 0.005f * Ps, Lighten(Wood, 0.05f), Gz, 2.6f);
		Chips(F, PosCm, Up, Rt, N(FMath::Min(30 + 40 * Sz, 100.0f)), 1.0f, 5.0f, 1.3f, 0.003f * Ps, Lighten(Wood, 0.1f), Gz, 1.2f, 0.0f, 0.004f);
		Dust(F, PosCm, Up, Rt, N(FMath::Min(4 + 8 * Sz, 24.0f)), 2.0f, 0.1f * Sq * S, (0.4f + 0.4f * Sz) * S, 2.4f, 0.35f, X.Puff(0.55f), Wind, Gz, 1.3f);
		if (Mat == EBRDestMat::Foliage)
		{
			// a branch comes down: leaves and twigs flutter off
			Flakes(F, PosCm, Up, Rt, N(FMath::Min(10 + 30 * Sz, 80.0f)), 2.5f, 0.03f * Ps, X.Col(TEXT("leafColor"), FLinearColor(0.07f, 0.1f, 0.03f)), Gz, Wind, 4.0f, 1.4f);
		}
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_wood")), PosCm, Vol, Pitch, Delay);
		break;
	}
	case EBRDestMat::SheetMetal:
	case EBRDestMat::SteelPlate:
	{
		Flakes(F, PosCm, Up, Rt, N(FMath::Min(10 + 30 * Sz, 60.0f)), 3.0f, 0.008f * Ps, X.Paint(COlive, false), Gz, Wind, 3.0f, 1.3f);
		Dust(F, PosCm, Up, Rt, N(FMath::Min(3 + 6 * Sz, 16.0f)), 2.0f, 0.08f * Sq * S, (0.3f + 0.3f * Sz) * S, 2.0f, 0.25f, FLinearColor(0.7f, 0.68f, 0.64f), Wind, Gz, 1.3f);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_metal")), PosCm, Vol, Pitch * (Mat == EBRDestMat::SteelPlate ? 0.8f : 1.0f), Delay);
		break;
	}
	case EBRDestMat::Glass:
	{
		// the pane lets go: a shower of shards, mostly falling, glinting where they land
		const FLinearColor C = X.Chip(0.8f);
		const float Glint = X.L(TEXT("shards"), TEXT("glints"), X.Num(TEXT("glints"), 1.0f));
		Shards(F, PosCm, Up, Rt, N(FMath::Min(50 + 140 * Sz, 260.0f)), 0.5f, 3.5f, 1.4f, 0.01f * FMath::Clamp(Sq, 0.6f, 1.6f) * Ps, Gz, Pk, C, Glint);
		Shards(F, PosCm, Up, Rt, N(FMath::Min(40 + 60 * Sz, 140.0f)), 0.5f, 3.0f, 1.5f, 0.004f * Ps, Gz, Pk, C, Glint);
		Dust(F, PosCm, Up, Rt, N(3 + 3 * Sz), 1.5f, 0.05f * S, 0.3f * Sq * S, 1.2f, 0.18f, X.Puff(0.75f), Wind, Gz, 1.2f);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_glass")), PosCm, Vol * 1.1f, Pitch, Delay);
		break;
	}
	case EBRDestMat::Ceramic:
	{
		const FLinearColor C = X.Chip(0.7f);
		Shards(F, PosCm, Up, Rt, N(FMath::Min(30 + 80 * Sz, 160.0f)), 1.0f, 4.5f, 1.3f, 0.012f * Ps, Gz, Pk, C, X.L(TEXT("shards"), TEXT("glints"), X.Num(TEXT("glints"), 0.2f)), 1.0f);
		Dust(F, PosCm, Up, Rt, N(4 + 6 * Sz), 2.0f, 0.06f * S, (0.3f + 0.4f * Sz) * S, 2.0f, 0.35f, X.Puff(0.5f), Wind, Gz, 1.3f);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_ceramic")), PosCm, Vol, Pitch, Delay);
		break;
	}
	case EBRDestMat::Plastic:
	case EBRDestMat::Rubber:
	{
		const FLinearColor C = X.bLook ? X.Look * 0.6f : X.Chip(Mat == EBRDestMat::Rubber ? 0.5f : 0.4f);
		Sticks(F, PosCm, Up, Rt, N(FMath::Min(10 + 30 * Sz, 60.0f)), 1.0f, 5.0f, 1.3f, 0.02f * Ps, 0.006f * Ps, C, Gz, 2.2f);
		Dust(F, PosCm, Up, Rt, N(2 + 3 * Sz), 1.5f, 0.05f * S, (0.2f + 0.2f * Sz) * S, 1.4f, 0.18f, FLinearColor(0.85f, 0.85f, 0.84f), Wind, Gz, 1.2f);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), Mat == EBRDestMat::Rubber ? TEXT("dest_deb_rubber") : TEXT("dest_break_plastic")), PosCm, Vol, Pitch, Delay);
		break;
	}
	case EBRDestMat::Soft:
	{
		const FLinearColor Fill = X.Col(TEXT("fillColor"), X.Chip(0.8f));
		Chips(F, PosCm, Up, Rt, N(FMath::Min(60 + 120 * Sz, 220.0f)), 0.5f, 3.0f, 1.2f, 0.003f * Ps, Fill, Gz, 1.4f, 0.0f, 0.004f);
		Dust(F, PosCm, Up, Rt, N(6 + 8 * Sz), 2.0f, 0.1f * S, (0.5f + 0.5f * Sz) * S, 3.0f, 0.4f, X.Puff(0.5f), Wind, Gz, 1.3f);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dest_break_soft")), PosCm, Vol, Pitch, Delay);
		break;
	}
	case EBRDestMat::Soil:
	default:
	{
		F->Impact(EBRSurface::Dirt, PosCm, Up, -Up, DistM, 3000.0f * Sz);
		if (bBreakSound) Sound(F, X.Sound(TEXT("break"), TEXT("dirt_thud")), PosCm, Vol, Pitch, Delay);
		break;
	}
	}
	F->FlushFx();
	GK = FKnobs();
	GX = nullptr;
	GCtx = -1;
	GFxStats.Add((FPlatformTime::Seconds() - T0) * 1000.0);
	if (CVarDestFxLog.GetValueOnGameThread() > 0)
	{
		UE_LOG(LogBRDestFx, Display, TEXT("BRDESTFX break %s/%s size %.0f cm dist %.1f m, %d parts, %d debris"), MatName(Mat), *X.Id.ToString(), SizeCm, DistM,
		       F->GetParticleCount(), F->GetDebrisCount());
	}
}

void DebrisContact(UWorld* World, EBRDestMat Mat, const FVector& PosCm, float SpeedMs, float SizeCm, FName MaterialId)
{
	UBRFxSubsystem* F = GetFx(World);
	if (!F || !World->IsGameWorld() || SpeedMs < 0.8f)
	{
		return;
	}
	// rate limit: one sound per piece-sized neighbourhood per 0.12 s, at most 14 per second overall
	const float Radius = FMath::Clamp(SizeCm * 1.5f, 25.0f, 150.0f);
	const bool bSound = F->AllowContactSound(PosCm, 0.12f, Radius, 14);
	if (!bSound)
	{
		return;
	}
	const FFx X = Resolve(Mat, MaterialId.IsNone() ? MaterialNear(World, PosCm, SizeCm, Mat) : MaterialId);
	const FVector L = F->GetListenerPos();
	const float DistM = FVector::Dist(L, PosCm) / 100.0f;
	const float SizeK = FMath::Sqrt(FMath::Clamp(SizeCm / 20.0f, 0.05f, 6.0f));
	const float Vol = FMath::Clamp(SpeedMs / 6.0f, 0.05f, 1.0f) * FMath::Clamp(SizeK, 0.25f, 1.6f) * X.SoundNum(TEXT("volume"), 1.0f);
	const float Pitch = FMath::Clamp(FMath::Pow(20.0f / FMath::Max(SizeCm, 1.0f), 0.22f), 0.7f, 1.6f) * X.SoundNum(TEXT("pitch"), 1.0f);
	const TCHAR* Def = nullptr;
	switch (Mat)
	{
	case EBRDestMat::Concrete:
	case EBRDestMat::Stone: Def = TEXT("dest_deb_stone"); break;
	case EBRDestMat::Wood:
	case EBRDestMat::Foliage: Def = TEXT("dest_deb_wood"); break;
	case EBRDestMat::SheetMetal:
	case EBRDestMat::SteelPlate: Def = TEXT("dest_deb_metal"); break;
	case EBRDestMat::Glass: Def = TEXT("dest_deb_glass"); break;
	case EBRDestMat::Ceramic: Def = TEXT("dest_deb_ceramic"); break;
	case EBRDestMat::Plastic: Def = TEXT("dest_deb_plastic"); break;
	case EBRDestMat::Rubber: Def = TEXT("dest_deb_rubber"); break;
	case EBRDestMat::Soft: Def = TEXT("dest_deb_soft"); break;
	default: Def = TEXT("dirt_thud"); break;
	}
	const FString Snd = X.Sound(TEXT("debris"), Def);
	if (Vol > 0.04f)
	{
		// small pieces: short-range attenuation; big ones carry
		Sound(F, Snd, PosCm, Snd == TEXT("dirt_thud") ? Vol * 0.4f : Vol, Pitch * (Mat == EBRDestMat::SteelPlate ? 0.8f : 1.0f), FMath::Max(0.0f, DistM / GSos),
		      SizeCm < 40.0f);
	}
	// a puff / a few chips where a hard brittle piece lands hard
	if (SpeedMs > 2.5f && SizeCm > 4.0f)
	{
		GX = &X;
		GMat = Mat;
		GMesh = CVarVfxMesh.GetValueOnGameThread() != 0;
		GCtx = GMesh ? F->MakeCollisionContext(PosCm, FVector::UpVector, 80.0f, 0.0f, PosCm.Z - 3.0f) : -1;
		GMesh = GMesh && GCtx >= 0;
		const float G = PosCm.Z - 50.0f;
		const FVector Wind = F->GetWind(PosCm);
		const float S = FMath::Clamp(SizeCm / 30.0f, 0.2f, 2.0f) * FMath::Clamp(SpeedMs / 6.0f, 0.3f, 1.5f);
		switch (Mat)
		{
		case EBRDestMat::Concrete:
		case EBRDestMat::Stone:
			Dust(F, PosCm, FVector::UpVector, FVector::RightVector, N(2 + 3 * S), 1.5f, 0.05f * S, 0.35f * S, 2.2f, 0.3f, X.Puff(0.55f), Wind, G, 1.3f);
			Chips(F, PosCm, FVector::UpVector, FVector::RightVector, N(3 + 5 * S), 0.5f, 2.5f, 1.2f, 0.004f, X.Chip(0.62f), G, 0.8f);
			break;
		case EBRDestMat::Glass:
			Shards(F, PosCm, FVector::UpVector, FVector::RightVector, N(4 + 6 * S), 0.5f, 2.0f, 1.2f, 0.004f, G, 1.0f, X.Chip(0.8f), X.L(TEXT("shards"), TEXT("glints"), X.Num(TEXT("glints"), 1.0f)));
			break;
		case EBRDestMat::Soil:
		case EBRDestMat::Soft:
			Dust(F, PosCm, FVector::UpVector, FVector::RightVector, N(2 + 2 * S), 1.2f, 0.05f * S, 0.3f * S, 1.8f, 0.3f, X.Puff(0.5f), Wind, G, 1.3f);
			break;
		default: break;
		}
		F->FlushFx();
	}
	GK = FKnobs();
	GX = nullptr;
	GCtx = -1;
}
} // namespace BRDestFx

// ─── W2 VFX test / profiling console (offscreen stills: -ExecCmds="br.At 6 br.vfx.Impact concrete ...") ─────────────────
namespace BRDestFxConsole
{
using namespace BRDestFxImpl;

EBRDestMat ArchetypeOf(FName Id)
{
	const FBRMaterialDef* D = BRData::FindMaterial(Id);
	return D ? D->Archetype : EBRDestMat::Concrete;
}

FAutoConsoleCommandWithWorldAndArgs CmdImpact(TEXT("br.vfx.Impact"),
	TEXT("br.vfx.Impact <materialId> <x> <y> <z> <nx> <ny> <nz> [energyJ=1700] [speedMs=900] [diamMm=5.7] [exit=0] [distM=from camera]: "
	     "BRDestFx::Impact with a synthetic hit (bullet along -normal)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 7 || !W)
		{
			return;
		}
		const FName Id(*A[0]);
		FBRDestHit H;
		H.PointCm = FVector(FCString::Atod(*A[1]), FCString::Atod(*A[2]), FCString::Atod(*A[3]));
		H.Normal = FVector(FCString::Atod(*A[4]), FCString::Atod(*A[5]), FCString::Atod(*A[6])).GetSafeNormal();
		H.EnergyJ = A.Num() > 7 ? FCString::Atof(*A[7]) : 1700.0f;
		H.SpeedMs = A.Num() > 8 ? FCString::Atof(*A[8]) : 900.0f;
		H.DiameterM = (A.Num() > 9 ? FCString::Atof(*A[9]) : 5.7f) / 1000.0f;
		H.MassKg = 2.0f * H.EnergyJ / FMath::Max(1.0f, H.SpeedMs * H.SpeedMs);
		const bool bExit = A.Num() > 10 && FCString::Atoi(*A[10]) != 0;
		H.Dir = bExit ? H.Normal : -H.Normal;
		H.MaterialId = Id;
		FBRPenetration P;
		P.DepositedJ = H.EnergyJ * (bExit ? 0.3f : 1.0f);
		P.EntryRadiusCm = H.DiameterM * 100.0f * 0.9f;
		P.ExitRadiusCm = H.DiameterM * 100.0f * 1.6f;
		UBRFxSubsystem* F = W->GetSubsystem<UBRFxSubsystem>();
		const float DistM = A.Num() > 11 ? FCString::Atof(*A[11]) : (F ? FVector::Dist(F->GetListenerPos(), H.PointCm) / 100.0f : 10.0f);
		BRDestFx::Impact(W, ArchetypeOf(Id), H, P, bExit, DistM);
	}));

FAutoConsoleCommandWithWorldAndArgs CmdBreak(TEXT("br.vfx.Break"), TEXT("br.vfx.Break <materialId> <x> <y> <z> <sizeCm>: BRDestFx::Break."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (A.Num() < 5 || !W)
		{
			return;
		}
		const FName Id(*A[0]);
		BRDestFx::Break(W, ArchetypeOf(Id), FVector(FCString::Atod(*A[1]), FCString::Atod(*A[2]), FCString::Atod(*A[3])), FCString::Atof(*A[4]), Id);
	}));

FAutoConsoleCommandWithWorldAndArgs CmdPipe(TEXT("br.vfx.Pieces"),
	TEXT("br.vfx.Pieces <materialId> <x> <y> <z> <vx> <vy> <vz> <sizeCm> <count>: UBRFxSubsystem::SpawnDebrisParticles (PIPE hand-off test, cm/s)."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRFxSubsystem* F = W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr;
		if (A.Num() < 9 || !F)
		{
			return;
		}
		const FName Id(*A[0]);
		F->SpawnDebrisParticles(Id, static_cast<uint8>(ArchetypeOf(Id)), FVector(FCString::Atod(*A[1]), FCString::Atod(*A[2]), FCString::Atod(*A[3])),
		                        FVector(FCString::Atod(*A[4]), FCString::Atod(*A[5]), FCString::Atod(*A[6])), FCString::Atof(*A[7]), FCString::Atoi(*A[8]));
	}));

FAutoConsoleCommandWithWorldAndArgs CmdStats(TEXT("br.vfx.Stats"), TEXT("br.vfx.Stats [reset=1]: FX call cost (p50 / p90 / p99 / max ms), live sprites / debris, last frame GT / worker ms."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		UBRFxSubsystem* F = W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr;
		TArray<float> V = GFxStats.All;
		V.Sort();
		auto Pct = [&V](float Q) { return V.Num() ? V[FMath::Clamp(FMath::FloorToInt(Q * (V.Num() - 1) + 0.5f), 0, V.Num() - 1)] : 0.0f; };
		float Gt = 0.0f, Wk = 0.0f, Sp = 0.0f;
		int32 Ctx = 0;
		if (F)
		{
			F->GetVfxTimings(Gt, Wk, Sp, Ctx);
		}
		UE_LOG(LogBRDestFx, Display, TEXT("BRVFX stats: calls %d mean %.3f p50 %.3f p90 %.3f p99 %.3f max %.3f ms | sprites %d debris %d ctx %d | frame: debris GT %.3f ms worker %.3f ms sprite push %.3f ms"),
		       GFxStats.N, GFxStats.N ? GFxStats.Sum / GFxStats.N : 0.0, Pct(0.5f), Pct(0.9f), Pct(0.99f), GFxStats.Max,
		       F ? F->GetParticleCount() : 0, F ? F->GetDebrisCount() : 0, Ctx, Gt, Wk, Sp);
		if (A.Num() == 0 || FCString::Atoi(*A[0]) != 0)
		{
			GFxStats = FFxStats();
		}
	}));

FAutoConsoleCommandWithWorldAndArgs CmdClear(TEXT("br.vfx.Clear"), TEXT("br.vfx.Clear: removes FX particles, debris, haze, decals."),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& A, UWorld* W)
	{
		if (UBRFxSubsystem* F = W ? W->GetSubsystem<UBRFxSubsystem>() : nullptr)
		{
			F->ClearAll();
		}
	}));
}
