#include "Data/BRBehaviour.h"

#include "Data/BRGameData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "GameFramework/Actor.h"

UBRBehaviour::UBRBehaviour()
{
	PrimaryComponentTick.bCanEverTick = false;
}

namespace
{
	TMap<FString, BRBehaviours::FClassFn>& BehaviourMap()
	{
		static TMap<FString, BRBehaviours::FClassFn> M;
		return M;
	}
	TMap<FString, BRGenerators::FFn>& GeneratorMap()
	{
		static TMap<FString, BRGenerators::FFn> M;
		return M;
	}
}

namespace BRBehaviours
{
void Register(const TCHAR* Type, FClassFn Fn)
{
	BehaviourMap().Add(FString(Type).ToLower(), Fn);
}

UClass* Find(const FString& Type)
{
	const FClassFn* Fn = BehaviourMap().Find(Type.ToLower());
	return Fn ? (*Fn)() : nullptr;
}

TArray<FString> Types()
{
	TArray<FString> Out;
	BehaviourMap().GetKeys(Out);
	Out.Sort();
	return Out;
}

UBRBehaviour* AddTo(AActor* Owner, const TSharedPtr<FJsonValue>& Def, const TSharedPtr<FJsonObject>& Spec)
{
	if (!Owner || !Def)
	{
		return nullptr;
	}
	FString TypeName;
	TSharedPtr<FJsonObject> Params;
	if (Def->Type == EJson::String)
	{
		TypeName = Def->AsString();
		Params = MakeShared<FJsonObject>();
	}
	else if (Def->Type == EJson::Object)
	{
		Params = Def->AsObject();
		TypeName = BRData::Str(Params, TEXT("type"));
	}
	UClass* C = Find(TypeName);
	if (!C)
	{
		UE_LOG(LogBRData, Warning, TEXT("%s: unknown behaviour '%s' (known: %s)"), *Owner->GetName(), *TypeName, *FString::Join(Types(), TEXT(", ")));
		return nullptr;
	}
	UBRBehaviour* B = NewObject<UBRBehaviour>(Owner, C, MakeUniqueObjectName(Owner, C, FName(*FString::Printf(TEXT("BR_%s"), *TypeName))));
	B->Type = FName(*TypeName.ToLower());
	B->Priority = static_cast<int32>(BRData::Num(Params, TEXT("priority"), B->Priority));
	B->Configure(Params, Spec);
	Owner->AddInstanceComponent(B);
	B->RegisterComponent();
	return B;
}
} // namespace BRBehaviours

namespace BRGenerators
{
void Register(const TCHAR* Name, FFn Fn)
{
	GeneratorMap().Add(FString(Name).ToLower(), MoveTemp(Fn));
}

const FFn* Find(const FString& Name)
{
	return GeneratorMap().Find(Name.ToLower());
}

TArray<FString> Names()
{
	TArray<FString> Out;
	GeneratorMap().GetKeys(Out);
	Out.Sort();
	return Out;
}
} // namespace BRGenerators
