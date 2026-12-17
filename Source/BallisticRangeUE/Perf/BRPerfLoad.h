// W11 STUTTER: LoadObject of an object path whose package does not exist is not free in the uncooked -game: it completes
// EVERY async load in flight on the game thread (FlushAsyncLoading) and probes the file system. The weapon code probes
// numbered sound variants _1.._8 (4 exist), MI_ArmsHero_ / MI_Arms_ / MI_Gun_ material names and FX variants that way: 110
// such probes per run in the wave-11 user scenario. LoadIfExists probes the package file first (cached per package, no
// FlushAsyncLoading) and only calls LoadObject when it exists. br.perf.ArProbe 0 (rollback) = plain LoadObject.
#pragma once
#include "CoreMinimal.h"
#include "UObject/UObjectGlobals.h"

namespace BRPerfLoad
{
/** False only when no package file exists for ObjectPath ("/Game/Dir/Name.Name"); cached per package. */
BALLISTICRANGEUE_API bool MayExist(const FString& ObjectPath);

/** FindObject, else (if the registry says it may exist) LoadObject. */
template <typename T>
T* LoadIfExists(const FString& ObjectPath, uint32 LoadFlags = LOAD_NoWarn | LOAD_Quiet)
{
	if (T* Found = FindObject<T>(nullptr, *ObjectPath))
	{
		return Found;
	}
	if (!MayExist(ObjectPath))
	{
		return nullptr;
	}
	return LoadObject<T>(nullptr, *ObjectPath, nullptr, LoadFlags);
}
}
