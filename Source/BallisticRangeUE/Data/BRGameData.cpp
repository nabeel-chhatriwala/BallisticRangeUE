#include "Data/BRGameData.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY(LogBRData);

namespace
{
	struct FArchetypeInfo
	{
		EBRDestMat A;
		const TCHAR* Name;
		float Density;
		float Thickness;
	};
	// built-in fallbacks (used only when no material of that archetype exists in the JSON)
	const FArchetypeInfo GArchetypes[] = {
		{EBRDestMat::SteelPlate, TEXT("SteelPlate"), 7850.f, 1.0f},
		{EBRDestMat::SheetMetal, TEXT("SheetMetal"), 7850.f, 0.12f},
		{EBRDestMat::Wood, TEXT("Wood"), 500.f, 0.f},
		{EBRDestMat::Concrete, TEXT("Concrete"), 2300.f, 0.f},
		{EBRDestMat::Stone, TEXT("Stone"), 2650.f, 0.f},
		{EBRDestMat::Glass, TEXT("Glass"), 2500.f, 0.4f},
		{EBRDestMat::Ceramic, TEXT("Ceramic"), 2300.f, 0.8f},
		{EBRDestMat::Plastic, TEXT("Plastic"), 950.f, 0.3f},
		{EBRDestMat::Rubber, TEXT("Rubber"), 1150.f, 1.0f},
		{EBRDestMat::Soft, TEXT("Soft"), 600.f, 0.f},
		{EBRDestMat::Foliage, TEXT("Foliage"), 700.f, 0.f},
		{EBRDestMat::Soil, TEXT("Soil"), 1600.f, 0.f},
	};

	struct FBRDataState
	{
		bool bLoaded = false;
		int32 Version = 0;
		TMap<FName, FBRMaterialDef> Materials;
		TArray<FName> MaterialOrder;          // classification order (priority desc, then file order)
		TMap<uint8, FName> ArchetypeDefault;
		TMap<FName, FBRSpawnDef> Spawnables;
		TArray<BRData::FPlacement> Layout;
		TArray<BRData::FAttachRule> Attach;
		TMap<FString, FDateTime> Stamps;      // file -> mtime at last load
		FBRMaterialDef Fallback[UE_ARRAY_COUNT(GArchetypes)];
	};
	FBRDataState& St()
	{
		static FBRDataState S;
		return S;
	}

	uint32 FolderFlag(const FString& RelPath)
	{
		if (RelPath.StartsWith(TEXT("Materials/"))) return BRData::ChMaterials;
		if (RelPath.StartsWith(TEXT("Spawnables/"))) return BRData::ChSpawnables;
		if (RelPath.StartsWith(TEXT("Layout/"))) return BRData::ChLayout;
		if (RelPath.StartsWith(TEXT("Attach/"))) return BRData::ChAttach;
		return BRData::ChOther;
	}

	void ScanFiles(TMap<FString, FDateTime>& Out)
	{
		const FString Root = BRData::Root();
		IFileManager::Get().IterateDirectoryStatRecursively(*Root, [&Out](const TCHAR* Path, const FFileStatData& Stat)
		{
			if (!Stat.bIsDirectory && FString(Path).EndsWith(TEXT(".json")))
			{
				Out.Add(FPaths::ConvertRelativePathToFull(Path), Stat.ModificationTime);
			}
			return true;
		});
	}

	FString RelOf(const FString& Full)
	{
		FString R = Full;
		const FString Root = FPaths::ConvertRelativePathToFull(BRData::Root()) / TEXT("");
		R.RemoveFromStart(Root);
		R.ReplaceInline(TEXT("\\"), TEXT("/"));
		return R;
	}

	TArray<FString> SortedFiles(const TMap<FString, FDateTime>& Files, const TCHAR* Folder)
	{
		TArray<FString> Out;
		for (const auto& KV : Files)
		{
			if (RelOf(KV.Key).StartsWith(Folder))
			{
				Out.Add(KV.Key);
			}
		}
		Out.Sort();
		return Out;
	}

	void BuildFallbacks()
	{
		FBRDataState& S = St();
		for (int32 I = 0; I < UE_ARRAY_COUNT(GArchetypes); ++I)
		{
			FBRMaterialDef& D = S.Fallback[I];
			D.Id = FName(*FString::Printf(TEXT("_%s"), GArchetypes[I].Name));
			D.Archetype = GArchetypes[I].A;
			D.DensityKgM3 = GArchetypes[I].Density;
			D.ThicknessCm = GArchetypes[I].Thickness;
			D.Json = MakeShared<FJsonObject>();
		}
	}

	FBRMaterialDef ParseMaterial(FName Id, const TSharedPtr<FJsonObject>& J)
	{
		FBRMaterialDef D;
		D.Id = Id;
		D.Json = J;
		const FString A = BRData::Str(J, TEXT("archetype"));
		if (!BRData::ParseArchetype(A, D.Archetype))
		{
			UE_LOG(LogBRData, Warning, TEXT("material %s: unknown archetype '%s'"), *Id.ToString(), *A);
		}
		D.DensityKgM3 = BRData::Num(J, TEXT("density"), 1000.0);
		D.Strength = BRData::Num(J, TEXT("strength"), 1.0);
		D.ThicknessCm = BRData::Num(J, TEXT("thicknessCm"), 0.0);
		D.InteriorColor = BRData::Color(J, TEXT("interiorColor"), FLinearColor(0.3f, 0.3f, 0.3f));
		const FString Fx = BRData::Str(J, TEXT("fxSet"));
		D.FxSet = Fx.IsEmpty() ? NAME_None : FName(*Fx);
		const FString Snd = BRData::Str(J, TEXT("soundSet"));
		D.SoundSet = Snd.IsEmpty() ? NAME_None : FName(*Snd);
		D.ClassifyPriority = static_cast<int32>(BRData::Num(J, TEXT("classifyPriority"), 0.0));
		const TArray<TSharedPtr<FJsonValue>>* Kw = nullptr;
		if (J->TryGetArrayField(TEXT("keywords"), Kw))
		{
			for (const TSharedPtr<FJsonValue>& V : *Kw)
			{
				D.Keywords.Add(V->AsString().ToLower());
			}
		}
		return D;
	}

	TSharedPtr<FJsonObject> ResolveSpawnable(const FName Id, const TMap<FName, TSharedPtr<FJsonObject>>& Raw, TSet<FName>& Visiting)
	{
		const TSharedPtr<FJsonObject>* R = Raw.Find(Id);
		if (!R)
		{
			return nullptr;
		}
		const FString Parent = BRData::Str(*R, TEXT("extends"));
		if (Parent.IsEmpty())
		{
			return *R;
		}
		if (Visiting.Contains(Id))
		{
			UE_LOG(LogBRData, Error, TEXT("spawnable %s: 'extends' cycle"), *Id.ToString());
			return *R;
		}
		Visiting.Add(Id);
		TSharedPtr<FJsonObject> Base = ResolveSpawnable(FName(*Parent), Raw, Visiting);
		if (!Base)
		{
			UE_LOG(LogBRData, Error, TEXT("spawnable %s extends unknown '%s'"), *Id.ToString(), *Parent);
			return *R;
		}
		TSharedPtr<FJsonObject> Out = BRData::Merge(Base, *R);
		Out->RemoveField(TEXT("extends"));
		Out->SetStringField(TEXT("id"), Id.ToString());
		return Out;
	}
}

namespace BRData
{
FString Root()
{
	return FPaths::ProjectConfigDir() / TEXT("BRData");
}

void EnsureLoaded()
{
	if (!St().bLoaded)
	{
		Reload();
	}
}

uint32 PollChanges()
{
	FBRDataState& S = St();
	if (!S.bLoaded)
	{
		return ChMaterials | ChSpawnables | ChLayout | ChAttach | ChOther;
	}
	TMap<FString, FDateTime> Now;
	ScanFiles(Now);
	uint32 Flags = 0;
	for (const auto& KV : Now)
	{
		const FDateTime* Old = S.Stamps.Find(KV.Key);
		if (!Old || *Old != KV.Value)
		{
			Flags |= FolderFlag(RelOf(KV.Key));
		}
	}
	for (const auto& KV : S.Stamps)
	{
		if (!Now.Contains(KV.Key))
		{
			Flags |= FolderFlag(RelOf(KV.Key));
		}
	}
	return Flags;
}

uint32 Reload()
{
	FBRDataState& S = St();
	const uint32 Changed = PollChanges();
	BuildFallbacks();
	S.Materials.Reset();
	S.MaterialOrder.Reset();
	S.ArchetypeDefault.Reset();
	S.Spawnables.Reset();
	S.Layout.Reset();
	S.Attach.Reset();
	S.Stamps.Reset();
	ScanFiles(S.Stamps);
	int32 Errors = 0;

	// ── materials: merge per id across files ──
	TMap<FName, TSharedPtr<FJsonObject>> MatJson;
	TArray<FName> FileOrder;
	for (const FString& F : SortedFiles(S.Stamps, TEXT("Materials/")))
	{
		FString Err;
		TSharedPtr<FJsonObject> J = LoadJsonFile(F, &Err);
		const TSharedPtr<FJsonObject>* Mats = nullptr;
		if (!J || !J->TryGetObjectField(TEXT("materials"), Mats))
		{
			UE_LOG(LogBRData, Error, TEXT("%s: %s"), *F, Err.IsEmpty() ? TEXT("no 'materials' object") : *Err);
			++Errors;
			continue;
		}
		for (const auto& KV : (*Mats)->Values)
		{
			const FName Id(*KV.Key);  // UE::FSharedString key
			if (KV.Value->Type != EJson::Object)
			{
				continue;
			}
			TSharedPtr<FJsonObject>& Slot = MatJson.FindOrAdd(Id);
			Slot = Merge(Slot, KV.Value->AsObject());
			FileOrder.AddUnique(Id);
		}
	}
	for (const FName Id : FileOrder)
	{
		FBRMaterialDef D = ParseMaterial(Id, MatJson[Id]);
		if (Bool(D.Json, TEXT("archetypeDefault"), false) || !S.ArchetypeDefault.Contains(static_cast<uint8>(D.Archetype)))
		{
			S.ArchetypeDefault.Add(static_cast<uint8>(D.Archetype), Id);
		}
		S.Materials.Add(Id, MoveTemp(D));
		S.MaterialOrder.Add(Id);
	}
	S.MaterialOrder.StableSort([&S](const FName A, const FName B) { return S.Materials[A].ClassifyPriority > S.Materials[B].ClassifyPriority; });

	// ── spawnables ──
	TMap<FName, TSharedPtr<FJsonObject>> Raw;
	TMap<FName, FString> RawFile;
	for (const FString& F : SortedFiles(S.Stamps, TEXT("Spawnables/")))
	{
		FString Err;
		TSharedPtr<FJsonObject> J = LoadJsonFile(F, &Err);
		if (!J)
		{
			UE_LOG(LogBRData, Error, TEXT("%s: %s"), *F, *Err);
			++Errors;
			continue;
		}
		TArray<TSharedPtr<FJsonObject>> Specs;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (J->TryGetArrayField(TEXT("spawnables"), Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				if (V->Type == EJson::Object)
				{
					Specs.Add(V->AsObject());
				}
			}
		}
		else
		{
			Specs.Add(J);
		}
		for (const TSharedPtr<FJsonObject>& Spec : Specs)
		{
			const FString Id = Str(Spec, TEXT("id"));
			if (Id.IsEmpty())
			{
				UE_LOG(LogBRData, Error, TEXT("%s: spawnable without 'id'"), *F);
				++Errors;
				continue;
			}
			if (Raw.Contains(FName(*Id)))
			{
				UE_LOG(LogBRData, Warning, TEXT("%s: spawnable '%s' redefined (was %s)"), *F, *Id, *RawFile[FName(*Id)]);
			}
			Raw.Add(FName(*Id), Spec);
			RawFile.Add(FName(*Id), F);
		}
	}
	for (const auto& KV : Raw)
	{
		TSet<FName> Visiting;
		FBRSpawnDef D;
		D.Id = KV.Key;
		D.Json = ResolveSpawnable(KV.Key, Raw, Visiting);
		D.SourceFile = RawFile[KV.Key];
		S.Spawnables.Add(KV.Key, MoveTemp(D));
	}

	// ── layout ──
	for (const FString& F : SortedFiles(S.Stamps, TEXT("Layout/")))
	{
		FString Err;
		TSharedPtr<FJsonObject> J = LoadJsonFile(F, &Err);
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!J || !J->TryGetArrayField(TEXT("place"), Arr))
		{
			UE_LOG(LogBRData, Error, TEXT("%s: %s"), *F, Err.IsEmpty() ? TEXT("no 'place' array") : *Err);
			++Errors;
			continue;
		}
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			if (V->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> P = V->AsObject();
			if (Bool(P, TEXT("disabled"), false))
			{
				continue;
			}
			FPlacement Pl;
			Pl.Id = FName(*Str(P, TEXT("id")));
			Pl.PosCm = Vec(P, TEXT("pos"), FVector::ZeroVector);
			Pl.YawDeg = Num(P, TEXT("yaw"), 0.0);
			Pl.bSnapGround = Str(P, TEXT("snap"), TEXT("ground")) == TEXT("ground");
			Pl.Overrides = Obj(P, TEXT("overrides"));
			Pl.SourceFile = F;
			S.Layout.Add(MoveTemp(Pl));
		}
	}

	// ── attach rules ──
	for (const FString& F : SortedFiles(S.Stamps, TEXT("Attach/")))
	{
		FString Err;
		TSharedPtr<FJsonObject> J = LoadJsonFile(F, &Err);
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (!J || !J->TryGetArrayField(TEXT("attach"), Arr))
		{
			UE_LOG(LogBRData, Error, TEXT("%s: %s"), *F, Err.IsEmpty() ? TEXT("no 'attach' array") : *Err);
			++Errors;
			continue;
		}
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			if (V->Type != EJson::Object)
			{
				continue;
			}
			const TSharedPtr<FJsonObject> R = V->AsObject();
			FAttachRule Rule;
			const TArray<TSharedPtr<FJsonValue>>* M = nullptr;
			if (R->TryGetArrayField(TEXT("match"), M))
			{
				for (const TSharedPtr<FJsonValue>& K : *M)
				{
					Rule.Match.Add(K->AsString().ToLower());
				}
			}
			const FString Mat = Str(R, TEXT("material"));
			Rule.Material = Mat.IsEmpty() ? NAME_None : FName(*Mat);
			const TArray<TSharedPtr<FJsonValue>>* B = nullptr;
			if (R->TryGetArrayField(TEXT("behaviours"), B))
			{
				Rule.Behaviours = *B;
			}
			if (Rule.Match.Num() > 0)
			{
				S.Attach.Add(MoveTemp(Rule));
			}
		}
	}

	S.bLoaded = true;
	++S.Version;
	UE_LOG(LogBRData, Log, TEXT("BRData v%d loaded from %s: %d materials, %d spawnables, %d placements, %d attach rules, %d errors"),
	       S.Version, *Root(), S.Materials.Num(), S.Spawnables.Num(), S.Layout.Num(), S.Attach.Num(), Errors);
	return Changed;
}

int32 Version()
{
	return St().Version;
}

const FBRMaterialDef* FindMaterial(FName Id)
{
	EnsureLoaded();
	return Id.IsNone() ? nullptr : St().Materials.Find(Id);
}

const FBRMaterialDef& DefaultFor(EBRDestMat Archetype)
{
	EnsureLoaded();
	FBRDataState& S = St();
	if (const FName* Id = S.ArchetypeDefault.Find(static_cast<uint8>(Archetype)))
	{
		if (const FBRMaterialDef* D = S.Materials.Find(*Id))
		{
			return *D;
		}
	}
	for (int32 I = 0; I < UE_ARRAY_COUNT(GArchetypes); ++I)
	{
		if (GArchetypes[I].A == Archetype)
		{
			return S.Fallback[I];
		}
	}
	return S.Fallback[UE_ARRAY_COUNT(GArchetypes) - 1];
}

const FBRMaterialDef& ResolveMaterial(FName Id, EBRDestMat Archetype)
{
	const FBRMaterialDef* D = FindMaterial(Id);
	return D ? *D : DefaultFor(Archetype);
}

const FBRMaterialDef* ClassifyByNames(const FString& LowerNames)
{
	EnsureLoaded();
	FBRDataState& S = St();
	for (const FName Id : S.MaterialOrder)
	{
		const FBRMaterialDef& D = S.Materials[Id];
		for (const FString& K : D.Keywords)
		{
			if (!K.IsEmpty() && LowerNames.Contains(K))
			{
				return &D;
			}
		}
	}
	return nullptr;
}

TArray<FName> MaterialIds()
{
	EnsureLoaded();
	TArray<FName> Out;
	St().Materials.GetKeys(Out);
	return Out;
}

const FBRSpawnDef* FindSpawnable(FName Id)
{
	EnsureLoaded();
	return St().Spawnables.Find(Id);
}

TArray<FName> SpawnableIds()
{
	EnsureLoaded();
	TArray<FName> Out;
	St().Spawnables.GetKeys(Out);
	Out.Sort(FNameLexicalLess());
	return Out;
}

const TArray<FPlacement>& Layout()
{
	EnsureLoaded();
	return St().Layout;
}

const TArray<FAttachRule>& AttachRules()
{
	EnsureLoaded();
	return St().Attach;
}

bool ParseArchetype(const FString& Str, EBRDestMat& Out)
{
	for (const FArchetypeInfo& A : GArchetypes)
	{
		if (Str.Equals(A.Name, ESearchCase::IgnoreCase))
		{
			Out = A.A;
			return true;
		}
	}
	return false;
}

const TCHAR* ArchetypeName(EBRDestMat Arch)
{
	for (const FArchetypeInfo& A : GArchetypes)
	{
		if (A.A == Arch)
		{
			return A.Name;
		}
	}
	return TEXT("?");
}

// ─── JSON helpers ───────────────────────────────────────────────────────────────────────────────────────────────────
TSharedPtr<FJsonObject> LoadJsonFile(const FString& Path, FString* OutError)
{
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		if (OutError) *OutError = TEXT("cannot read file");
		return nullptr;
	}
	TSharedPtr<FJsonObject> J;
	const TSharedRef<TJsonReader<>> R = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(R, J) || !J.IsValid())
	{
		if (OutError) *OutError = FString::Printf(TEXT("JSON parse error: %s"), *R->GetErrorMessage());
		return nullptr;
	}
	return J;
}

TSharedPtr<FJsonObject> Merge(const TSharedPtr<FJsonObject>& Base, const TSharedPtr<FJsonObject>& Over)
{
	TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
	if (Base)
	{
		for (const auto& KV : Base->Values)
		{
			Out->Values.Add(KV.Key, KV.Value);
		}
	}
	if (Over)
	{
		for (const auto& KV : Over->Values)
		{
			const TSharedPtr<FJsonValue>* Prev = Out->Values.Find(KV.Key);
			if (Prev && (*Prev)->Type == EJson::Object && KV.Value->Type == EJson::Object)
			{
				Out->Values.Add(KV.Key, MakeShared<FJsonValueObject>(Merge((*Prev)->AsObject(), KV.Value->AsObject())));
			}
			else
			{
				Out->Values.Add(KV.Key, KV.Value);
			}
		}
	}
	return Out;
}

TSharedPtr<FJsonValue> Get(const TSharedPtr<FJsonObject>& O, const FString& Path)
{
	if (!O)
	{
		return nullptr;
	}
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."));
	TSharedPtr<FJsonObject> Cur = O;
	for (int32 I = 0; I < Parts.Num(); ++I)
	{
		const TSharedPtr<FJsonValue> V = Cur->TryGetField(Parts[I]);
		if (!V.IsValid())
		{
			return nullptr;
		}
		if (I == Parts.Num() - 1)
		{
			return V;
		}
		if (V->Type != EJson::Object)
		{
			return nullptr;
		}
		Cur = V->AsObject();
	}
	return nullptr;
}

double Num(const TSharedPtr<FJsonObject>& O, const FString& Path, double Default)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	if (!V)
	{
		return Default;
	}
	if (V->Type == EJson::Number)
	{
		return V->AsNumber();
	}
	if (V->Type == EJson::String)
	{
		const FString S = V->AsString();
		return S.IsNumeric() ? FCString::Atod(*S) : Default;
	}
	if (V->Type == EJson::Boolean)
	{
		return V->AsBool() ? 1.0 : 0.0;
	}
	return Default;
}

FString Str(const TSharedPtr<FJsonObject>& O, const FString& Path, const FString& Default)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	if (!V || V->Type == EJson::Null || V->Type == EJson::Object || V->Type == EJson::Array)
	{
		return Default;
	}
	return V->AsString();
}

bool Bool(const TSharedPtr<FJsonObject>& O, const FString& Path, bool Default)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	if (!V)
	{
		return Default;
	}
	if (V->Type == EJson::Boolean)
	{
		return V->AsBool();
	}
	if (V->Type == EJson::Number)
	{
		return V->AsNumber() != 0.0;
	}
	if (V->Type == EJson::String)
	{
		const FString S = V->AsString().ToLower();
		return S == TEXT("true") || S == TEXT("1") || S == TEXT("yes") || S == TEXT("on");
	}
	return Default;
}

FVector Vec(const TSharedPtr<FJsonObject>& O, const FString& Path, const FVector& Default)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	if (!V)
	{
		return Default;
	}
	if (V->Type == EJson::Number)
	{
		return FVector(V->AsNumber());
	}
	if (V->Type == EJson::Array)
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
		if (A.Num() >= 3)
		{
			return FVector(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber());
		}
		if (A.Num() == 1)
		{
			return FVector(A[0]->AsNumber());
		}
	}
	return Default;
}

bool ParseColor(const FString& In, FLinearColor& Out)
{
	const FString S = In.TrimStartAndEnd().ToLower();
	if (S.StartsWith(TEXT("#")) && (S.Len() == 7 || S.Len() == 9))
	{
		Out = FLinearColor::FromSRGBColor(FColor::FromHex(S));
		return true;
	}
	struct FNamed { const TCHAR* N; float R, G, B; };
	// linear albedo of typical paints / finishes (not saturated sRGB primaries)
	static const FNamed Names[] = {
		{TEXT("red"), 0.45f, 0.025f, 0.02f}, {TEXT("darkred"), 0.20f, 0.012f, 0.01f}, {TEXT("orange"), 0.62f, 0.16f, 0.02f},
		{TEXT("yellow"), 0.62f, 0.47f, 0.03f}, {TEXT("green"), 0.05f, 0.22f, 0.04f}, {TEXT("olive"), 0.15f, 0.16f, 0.06f},
		{TEXT("blue"), 0.02f, 0.06f, 0.32f}, {TEXT("navy"), 0.01f, 0.02f, 0.09f}, {TEXT("purple"), 0.15f, 0.03f, 0.25f},
		{TEXT("pink"), 0.60f, 0.20f, 0.30f}, {TEXT("white"), 0.78f, 0.78f, 0.76f}, {TEXT("black"), 0.02f, 0.02f, 0.02f},
		{TEXT("grey"), 0.22f, 0.22f, 0.22f}, {TEXT("gray"), 0.22f, 0.22f, 0.22f}, {TEXT("silver"), 0.62f, 0.62f, 0.64f},
		{TEXT("gold"), 0.80f, 0.55f, 0.20f}, {TEXT("brown"), 0.16f, 0.08f, 0.035f}, {TEXT("tan"), 0.42f, 0.31f, 0.18f},
		{TEXT("khaki"), 0.36f, 0.32f, 0.18f}, {TEXT("rust"), 0.30f, 0.09f, 0.03f}, {TEXT("steel"), 0.50f, 0.50f, 0.52f},
		{TEXT("copper"), 0.85f, 0.45f, 0.30f}, {TEXT("brass"), 0.80f, 0.62f, 0.25f},
	};
	for (const FNamed& N : Names)
	{
		if (S == N.N)
		{
			Out = FLinearColor(N.R, N.G, N.B, 1.f);
			return true;
		}
	}
	TArray<FString> P;
	S.ParseIntoArray(P, TEXT(","));
	if (P.Num() >= 3 && P[0].IsNumeric() && P[1].IsNumeric() && P[2].IsNumeric())
	{
		Out = FLinearColor(FCString::Atof(*P[0]), FCString::Atof(*P[1]), FCString::Atof(*P[2]), P.Num() > 3 ? FCString::Atof(*P[3]) : 1.f);
		return true;
	}
	return false;
}

FLinearColor Color(const TSharedPtr<FJsonObject>& O, const FString& Path, const FLinearColor& Default)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	if (!V)
	{
		return Default;
	}
	FLinearColor C = Default;
	if (V->Type == EJson::String)
	{
		return ParseColor(V->AsString(), C) ? C : Default;
	}
	if (V->Type == EJson::Array)
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
		if (A.Num() >= 3)
		{
			return FLinearColor(A[0]->AsNumber(), A[1]->AsNumber(), A[2]->AsNumber(), A.Num() > 3 ? A[3]->AsNumber() : 1.0);
		}
	}
	return Default;
}

TSharedPtr<FJsonObject> Obj(const TSharedPtr<FJsonObject>& O, const FString& Path)
{
	const TSharedPtr<FJsonValue> V = Get(O, Path);
	return (V && V->Type == EJson::Object) ? V->AsObject() : nullptr;
}

void Set(const TSharedPtr<FJsonObject>& O, const FString& Path, const TSharedPtr<FJsonValue>& V)
{
	if (!O)
	{
		return;
	}
	TArray<FString> Parts;
	Path.ParseIntoArray(Parts, TEXT("."));
	TSharedPtr<FJsonObject> Cur = O;
	for (int32 I = 0; I < Parts.Num() - 1; ++I)
	{
		const TSharedPtr<FJsonValue> Next = Cur->TryGetField(Parts[I]);
		if (!Next.IsValid() || Next->Type != EJson::Object)
		{
			TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
			Cur->SetObjectField(Parts[I], N);
			Cur = N;
		}
		else
		{
			Cur = Next->AsObject();
		}
	}
	if (Parts.Num() > 0)
	{
		Cur->SetField(Parts.Last(), V);
	}
}

TSharedPtr<FJsonValue> ParseLoose(const FString& In)
{
	const FString S = In.TrimStartAndEnd();
	if (S.Equals(TEXT("true"), ESearchCase::IgnoreCase) || S.Equals(TEXT("false"), ESearchCase::IgnoreCase))
	{
		return MakeShared<FJsonValueBoolean>(S.Equals(TEXT("true"), ESearchCase::IgnoreCase));
	}
	if (S.IsNumeric())
	{
		return MakeShared<FJsonValueNumber>(FCString::Atod(*S));
	}
	if (S.Contains(TEXT(",")))
	{
		TArray<FString> P;
		S.ParseIntoArray(P, TEXT(","));
		bool bAllNum = true;
		for (const FString& X : P)
		{
			bAllNum &= X.TrimStartAndEnd().IsNumeric();
		}
		if (bAllNum)
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (const FString& X : P)
			{
				A.Add(MakeShared<FJsonValueNumber>(FCString::Atod(*X.TrimStartAndEnd())));
			}
			return MakeShared<FJsonValueArray>(A);
		}
	}
	return MakeShared<FJsonValueString>(S);
}
} // namespace BRData

double FBRMaterialDef::Num(const FString& Path, double Default) const
{
	return BRData::Num(Json, Path, Default);
}

FString FBRMaterialDef::Str(const FString& Path, const FString& Default) const
{
	return BRData::Str(Json, Path, Default);
}

bool FBRMaterialDef::Has(const FString& Path) const
{
	return BRData::Get(Json, Path).IsValid();
}
